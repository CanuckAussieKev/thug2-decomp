#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <utility>

#include "frontend/new_frontend_options.h"
#include "frontend/new_frontend_text.h"
#include "base/core/checked_index.h"
#include "base/maths/rect.h"

// NOT ORIGINAL - the new front end's pure parts (ours; see new_frontend.h): its data file, its small state file, the
// layout's frame, and the menus' state machine with their animation - no game, no renderer: they run
// offline.
namespace frontend::new_frontend {

constexpr std::uint32_t kDefaultSectionColour = 0xFFC9CBD0U; // ARGB: a section's colour when its entry has none
constexpr int kVisibleRowCount = 13;

// --- the data: <overlay>\frontend\levels.json (tools/pipeline/menu_level/frontend_levels.ts) ----------------------------

// Where a level is listed: its section and its index in the section.
struct LevelPlace {
    int section;
    int level;
};

// A choice of an option clicked: the option's row and the choice's index.
struct OptionChoice {
    int row;
    int choice;
};

struct StageMap {
    std::string name; // "BOSTON"
    std::string load; // its load script ("load_BO")
    std::string art;  // its loading screen (an image name: images\<art>.img.xbx)
    std::vector<std::string>
        art_variants_; // the level select's pictures to choose from (levels.json art_variants; [0] is `art`)
    std::vector<std::string>
        art_labels_; // a label per picture for the indicator (levels.json art_labels, e.g. "70%"; may be empty)
    int variant = 0; // the one shown (Q / E on the level select; saved in thug2-decomp-art.txt)
    std::string level_num_name_; // level_num as a script name ("LevelNum_BO"), or empty when it was a number
    int level_index_ = -1;       // level_num as a number (-1: a name - resolved by the game)
    std::string flag;            // its unlock flag's script name ("LEVEL_UNLOCKED_BO")
    std::string
        seen_flag_; // its seen flag's ("LEVEL_SEEN_BO"; "" none): outside a career the game's select locks by it
    bool hide_when_locked_ = false;
    // (round T3CHEATS4) the source game's own lock (levels.json career_lock - a ported level whose game locked it in
    // its level select): open once ported career `lock_career_`'s flag `lock_flag_` is set for any of its skaters;
    // while locked not listed when `lock_secret_`, or when `lock_special_flag_` is given and not set. Empty: none.
    std::string lock_career_;
    std::string lock_flag_;
    std::string lock_special_flag_;
    bool lock_secret_ = false;
    bool generic_art_ = false; // (the art is one of THUG2's generic loading screens: the level has none of its own)
    std::string game_tag_;
};

// The picture shown: the chosen variant, else `art`.
[[nodiscard]] inline const std::string& current_art(const StageMap& stage_map)
{
    return stage_map.variant >= 0 && std::cmp_less(stage_map.variant, stage_map.art_variants_.size()) ? core::at(stage_map.art_variants_, stage_map.variant) : stage_map.art;
}

struct Section {
    std::string id;               // "thug2", "thps3", "misc"...
    std::string tab;              // "THUG2", "THPS3", "Misc"
    std::string title;            // "TONY HAWK'S PRO SKATER 3"
    uint32_t colour = kDefaultSectionColour; // ARGB
    std::vector<StageMap> levels;
};

struct Catalogue {
    // The fields other code reads and sets.
    std::vector<Section>& sections() { return sections_; }
    [[nodiscard]] const std::vector<Section>& sections() const { return sections_; }
    std::vector<std::pair<std::string, std::string>>& get_menu_art() { return menu_art_; }
    [[nodiscard]] const std::vector<std::pair<std::string, std::string>>& get_menu_art() const { return menu_art_; }

private:
    std::vector<Section> sections_;
    std::vector<std::pair<std::string, std::string>> menu_art_; // a main menu item's id -> its image

public:
    // The image for a menu item ("" if none).
    [[nodiscard]] std::string menu_art(const std::string& id) const;
    // The level whose load script is `load` (any case): its section and index. None if none.
    [[nodiscard]] std::optional<LevelPlace> get_find(const std::string& load) const;
    // The level's next (`step` 1) or previous (-1) picture, wrapping. False when it has only one.
    bool cycle_art(const std::string& load, int step);
    // The saved picture choices applied / read back (only the levels not on their first picture).
    void apply_art_choices(const std::vector<std::pair<std::string, int>>& choices);
    [[nodiscard]] std::vector<std::pair<std::string, int>> art_choices() const;
};
// thug2-decomp-art.txt: one `<load script> <picture number>` line per level (0-based; '#' comments).
std::vector<std::pair<std::string, int>> parse_art_choices(const std::string& text);
std::string format_art_choices(const std::vector<std::pair<std::string, int>>& choices);

// The file's text into `out`. False (and why in `error`) when it isn't JSON of that shape (version 1); unknown fields
// are ignored.
bool parse_catalogue(const std::string& json, Catalogue* out, std::string* error);
// "#A48BFF" -> 0xFFA48BFF (`fallback` when it isn't #RRGGBB).
uint32_t parse_colour(const std::string& text, uint32_t fallback);

// --- the state file: thug2-decomp-frontend.txt next to the ini ---------------------------------------------------

struct SavedState {
    std::string last_level_; // the load script of the level last started (Continue)
};
// key=value lines (unknown keys ignored, '#' comments).
SavedState parse_state(const std::string& text);
std::string format_state(const SavedState& state);

// --- the frame -----------------------------------------------------------------------------------------------------

// The design is 1280 x 720 (docs/design/frontend/HMain.dc.html, HLevels.dc.html); in a window it keeps 16:9, as large
// as fits, centred: design point (x, y) is window point (left + x * scale, top + y * scale).
constexpr float kDesignWidth = 1280.0F;
constexpr float kDesignHeight = 720.0F;
struct TickCycle {
    // The fields other code reads and sets.
    [[nodiscard]] float left() const { return left_; }
    void set_left(float value) { left_ = value; }
    [[nodiscard]] float top() const { return top_; }
    void set_top(float value) { top_ = value; }
    [[nodiscard]] float scale() const { return scale_; }
    void set_scale(float value) { scale_ = value; }

private:
    float left_ = 0.0F, top_ = 0.0F, scale_ = 1.0F;

public:
    [[nodiscard]] float get_x(float x) const { return left_ + (x * scale_); }
    [[nodiscard]] float get_y(float y) const { return top_ + (y * scale_); }
    [[nodiscard]] float current_s(float v) const { return v * scale_; }
    // Window point -> design point.
    [[nodiscard]] float design_x(float x) const { return (x - left_) / scale_; }
    [[nodiscard]] float design_y(float y) const { return (y - top_) / scale_; }
};
TickCycle fit_frame(float window_width, float window_height);

// The art over its box, as CSS's object-fit: cover - the part of the picture (texture coordinates u0 v0 u1 v1) that
// fills a box of `box`'s size, centred, and panned: `pan` 0..1 slides the visible part across kCoverPanRange (a
// fraction of the picture) - the picture is first zoomed by 1 + kCoverPanRange so there is room.
struct Uv {
    float u0, v0, u1, v1;
};
constexpr float kCoverPanRange = 0.03F;
Uv cover_uv(maths::Size image, maths::Size box, float pan);

// --- motion --------------------------------------------------------------------------------------------------------

constexpr float kSelectSeconds = 0.18F; // the selection snaps in (with the skin's bounce: round GAMEUI)
constexpr float kWipeSeconds = 0.42F;   // a screen change: one diagonal wipe (the screen changes half-way)
constexpr float kLaunchSeconds = 0.55F; // a level confirmed: the name sliced, the art up through the gap
constexpr float kPanSeconds = 10.0F;    // the art pans across its range and back
float ease_out(float fraction);         // cubic: 1 - (1 - t)^3, t clamped to 0..1

// A row's selection amount: moves toward 1 (selected) or 0 at 1 / kSelectSeconds a second; drawn eased (going in, with
// the skin's bounce; going out, plainly).
struct RowAnim {
    // The fields other code reads and sets.
    void set_value(float value) { value_ = value; }

private:
    float value_ = 0.0F;
    bool rising_ = false;

public:
    void tick(bool selected, float dt);
    // (round GAMEUI: the skin's snap - past 1 and back, new_frontend_style.h settle)
    [[nodiscard]] float get_eased() const;
};

// --- the menus -----------------------------------------------------------------------------------------------------

// The screens. The new front end's own screens are only those with no menu of the game's behind them - the settings
// and the level select -, opened by a menu's item (NewFrontend_Open); every menu is the game's, restyled
// (new_frontend_mirror.h). Main and Pause are the roots they open on (never drawn: back at one, ours goes aside).
enum class Screen : uint8_t {
    kMain,    // the root in the front end
    kOptions, // thug2-decomp.ini's settings (new_frontend_options.h) and the game's GAME OPTIONS
    kLevels,  // the level select (Free Skate, the pause menu's Change level, the Level Editor's level, a network game's)
    kFreeze,  // the root in a level
};
constexpr int kScreens = 4;
const char* get_screen_name(Screen screen); // "main", "options", "levels", "pause" (the automation channel's names)
bool screen_from_name(const std::string& name, Screen* out);
bool is_pause_screen(Screen screen); // Pause - and Options / Levels when opened from it (over_pause)

// What the player did (the keyboard, a controller, the mouse - new_frontend.cpp turns them into these).
enum class Intake : uint8_t { kUp, kDown, kLeft, kRight, kConfirm, kBack, kPrevTab, kNextTab };

// What the menus ask the game for.
enum class ActionKind : uint8_t {
    kNone,
    kMoveSound,   // the selection moved (the menus' up / down sound)
    kChooseSound, // something chosen
    kBackSound,
    kGameOptions, // the game's GAME OPTIONS (in a level: the pause menu's)
    kOption,      // option: an index into Options::get_specs(), value: its choice
    kGuidedOpen,  // the Graphics tab's guided setup asked for (the caller gives the Menu its first step)
    kGuided,      // option: the guided step (Options::GuidedStep), value: the choice made there
    kGuidedBack,  // the guided setup left by Back (option: the step it was at)
    kSkate,       // load; levels: what the level select was opened for
};
// What the level select was opened for: Free Skate, the pause menu's change of level, the Level Editor's level, or a
// network game's level (the game's own level select made for the host options' Level or a network lobby's CHANGE
// LEVEL - ours over it, the choice handed to that select's own scripts).
// kGame (round NEWUI): the game's own level select in any other case (a story's or classic career's CHANGE LEVEL...) -
// its levels read from its items, a choice that item chosen.
enum class LevelsFor : uint8_t { kFreeSkate, kFreeze, kEdit, kNet, kGame };
struct ActStep {
    ActionKind kind = ActionKind::kNone;
    std::string load;
    std::string id;
    int value = 0;
    int option = -1;
    LevelsFor levels = LevelsFor::kFreeSkate;
};

// The art for a menu item's id (ours - Mirror::menu_item_style) when levels.json's menu_art has none (THUG2's own loading
// screens).
std::string default_art(const std::string& item_id);

// One section as the level select shows it: the levels to list (indices into Section::levels: a locked
// hide_when_locked level is left out) and whether each is locked (listed, but not skated).
struct SectionView {
    std::vector<int> levels;
    std::vector<bool> locked;
    // NOT ORIGINAL (TP-R14): a network game's level not every player can play - the words why (else empty)
    std::vector<std::string> why;
};

class Menu {
public:
    // The data (kept by the caller), each section's view, and the screens open (`stack`, the last shown): Back pops
    // them (back at the root: nothing - the caller steps ours aside). `levels`: what an open level select is for.
    void get_reset(const Catalogue* catalogue, std::vector<SectionView> views, const std::string& last_level,
                   std::vector<Screen> stack = {Screen::kMain}, LevelsFor levels = LevelsFor::kFreeSkate);
    void set_last_level(const std::string& load) { last_level_ = load; }
    // The sections' views made again (the locks changed): each section's row kept where it still is.
    void set_views(std::vector<SectionView> views);
    [[nodiscard]] const std::string& get_last_level() const { return last_level_; }
    // The options' choices, one per Options::get_specs() entry, and how each row stands in the settings model (greyed
    // with its reason when it isn't in effect, the value in use when another setting sets it, the choices possible
    // here) - every row of a tab is listed, in effect or not.
    void set_option_values(std::vector<int> choices);
    void set_option_states(std::vector<options::RowState> states) { option_states_ = std::move(states); }
    [[nodiscard]] const std::vector<int>& option_values() const { return options_; }
    // The row state of option `option` (a default one - in effect, every choice possible - when there is none).
    [[nodiscard]] const options::RowState& option_state(int option) const;
    void set_option_group(int group);

    // --- the Graphics tab's guided setup (new_frontend_options.h): one step at a time over the tab ---
    // A step's choices (the recommended one selected); kNone ends the setup.
    void set_guided(options::GuidedStep step, std::vector<options::GuidedChoice> choices);
    [[nodiscard]] options::GuidedStep guided_step() const { return guided_; }
    [[nodiscard]] const std::vector<options::GuidedChoice>& guided_choices() const { return guided_choices_; }
    [[nodiscard]] int guided_row() const { return guided_row_; }
    // Whether a group of the Graphics tab (levels::groups()) shows its settings.
    [[nodiscard]] bool group_open(int group) const;

    // A screen opened from outside the menus (with the wipe): the level select for `levels` when it's Levels.
    void unseal(Screen screen, LevelsFor levels = LevelsFor::kFreeSkate);

    // A key / button. The action, if any (a menu action at once; Skate only from Tick, after the launch).
    ActStep get_press(Intake input);
    // The mouse over an option row (its index), a level row, a game tab / option group; a click selects and chooses
    // (as Confirm); on a tab, the tab; on an option's choice, that choice.
    ActStep hover_item(int index);
    ActStep click_item(int index);
    ActStep hover_level(int row);
    ActStep click_level(int row);
    ActStep click_tab(int section);
    ActStep click_back();
    ActStep click_skate();
    ActStep click_choice(OptionChoice clicked);
    // The wheel: notches up (+) or down (-).
    ActStep get_wheel(int notches);

    // Time passes: the animations; the launch's Skate when it's over.
    ActStep tick(float dt);

    // --- the automation channel ---
    // The shown screen's item `id` selected (a level's load script or name; an option's key or "game_options";
    // "tab:<section id>" / "group:<group id>"). False if it isn't there (or disabled).
    bool select_id(const std::string& id);
    // The shown screen's selection as such an id ("" if none).
    [[nodiscard]] std::string chosen_item_id() const;

    // --- what is drawn ---
    [[nodiscard]] Screen get_shown() const { return shown_; } // the screen drawn (changes half-way through a wipe)
    [[nodiscard]] Screen get_target() const { return pile_.empty() ? Screen::kMain : pile_.back(); }
    [[nodiscard]] int deepness() const { return static_cast<int>(pile_.size()); }
    // Whether the screens open are the pause menu's (Options / Levels opened from it are drawn over the game too).
    [[nodiscard]] bool over_pause() const;
    [[nodiscard]] int get_selected() const; // the shown list's selection (-1: none)
    [[nodiscard]] LevelsFor levels_purpose() const { return levels_for_; }
    [[nodiscard]] int get_section_index() const { return section_; }
    [[nodiscard]] int level_row() const;                  // the selected row in the section's list (-1: an empty list)
    [[nodiscard]] const SectionView* get_view() const;    // the section's view (null: no sections)
    [[nodiscard]] const StageMap* selected_level() const; // (null: none)
    [[nodiscard]] bool selected_locked() const;
    // Why the selected level is locked for the network game (empty: not for that).
    [[nodiscard]] std::string selected_why() const;
    [[nodiscard]] int section_count() const { return static_cast<int>(views_.size()); }
    [[nodiscard]] const Catalogue* payload() const { return catalogue_; }
    // Options: the group shown, its rows (indices into Options::get_specs()) and the selected row (rows.size(): the
    // Game options row).
    [[nodiscard]] int option_group() const { return bundle_; }
    // The Game options row (the game's own sound and controls screen) closes the Sound tab only.
    [[nodiscard]] bool has_game_options_row() const;
    [[nodiscard]] const std::vector<int>& option_rows() const;
    [[nodiscard]] int option_row() const { return option_row_; }
    [[nodiscard]] int option_choice(int option) const;
    // The list's first row shown (animated toward keeping the selection in view): rows `visible_rows` tall.
    [[nodiscard]] float list_scroll() const { return scroll_; }
    void set_visible_rows(int rows) { visible_rows_ = rows > 0 ? rows : 1; }
    [[nodiscard]] int get_visible_rows() const { return visible_rows_; }
    // The rows' selection amounts (the current list).
    [[nodiscard]] float row_amount(int row) const;
    // The wipe under way: its 0..1 progress (-1: none) and its colour.
    [[nodiscard]] float wipe() const { return wipe_ < 0.0F ? -1.0F : wipe_ / kWipeSeconds; }
    [[nodiscard]] uint32_t wipe_colour() const { return wipe_colour_; }
    // The launch under way: its 0..1 progress (-1: none; it stays at 1 once Skate was given, until the next Reset),
    // and the level going.
    [[nodiscard]] float get_launch() const { return launch_ < 0.0F ? -1.0F : launch_ / kLaunchSeconds; }
    [[nodiscard]] const std::string& launch_load() const { return launch_load_; }
    // The game couldn't start the level: the launch undone (the menus take input again).
    void cancel_launch()
    {
        launch_ = -1.0F;
        launch_load_.clear();
    }
    [[nodiscard]] bool occupied() const { return wipe_ >= 0.0F || launch_ >= 0.0F; }
    // The art's pan, 0..1..0 over kPanSeconds * 2.
    [[nodiscard]] float get_pan() const;
    // (round GAMEUI) Seconds since the screen shown came up (its parts' entrance), and how many screens have come up
    // (the open sound: a change of it).
    [[nodiscard]] float opened() const { return opened_; }
    [[nodiscard]] int opens() const { return opens_; }
    // The colour of the section shown (the house yellow outside the level select).
    [[nodiscard]] uint32_t accent_colour() const;

    static constexpr uint32_t kHouseYellow = 0xFFF2E205;

private:
    // (Parts of select_id: on the level select a tab or a level; on the options screen a group, the game options or
    // a setting.)
    bool select_level_id(const std::string& id);
    bool select_option_id(const std::string& id);
    void get_go(Screen screen);
    void stack_off();
    void get_show(Screen screen); // (the wipe's half-way)
    void cut_to(Screen screen);   // (a change of screen without the wipe: over a level)
    [[nodiscard]] int list_count() const;
    ActStep move_to(int index);
    ActStep move_by(int step);
    ActStep move_level(int row);
    ActStep set_section(int section);
    ActStep change_option(int step, bool wrap);
    ActStep guided_press(Intake input);
    ActStep toggle_group();
    [[nodiscard]] bool graphics_tab() const;
    ActStep get_confirm();
    ActStep get_back();
    ActStep start_launch(const std::string& load);
    void clamp_scroll(bool snap);
    void reset_rows();

    const Catalogue* catalogue_ = nullptr;
    std::vector<SectionView> views_;
    std::vector<int> row_in_section_; // the row last selected in each section
    std::string last_level_;
    std::vector<Screen> pile_ = {Screen::kMain};
    Screen shown_ = Screen::kMain;
    LevelsFor levels_for_ = LevelsFor::kFreeSkate;
    int section_ = 0;
    std::vector<int> options_;
    std::vector<options::RowState> option_states_;
    int bundle_ = 0;
    int option_row_ = 0;
    std::vector<bool> group_open_;            // (the Graphics tab's groups)
    mutable std::vector<int> graphics_rows_;  // (its rows as shown - made again when a group opens or closes)
    mutable bool graphics_dirty_ = true;
    options::GuidedStep guided_ = options::GuidedStep::kNone;
    std::vector<options::GuidedChoice> guided_choices_;
    int guided_row_ = 0;
    float scroll_ = 0.0F, scroll_target_ = 0.0F;
    int visible_rows_ = kVisibleRowCount;
    std::vector<RowAnim> rows_;
    float wipe_ = -1.0F;
    bool switched_ = false;
    uint32_t wipe_colour_ = kHouseYellow;
    float opened_ = 0.0F;
    int opens_ = 0;
    float launch_ = -1.0F;
    std::string launch_load_;
    bool launch_fired_ = false;
    float clock_ = 0.0F;
};

// --- covering a change of screen -----------------------------------------------------------------------------------

// No original screen may show between ours and the next screen, nor on the way back (the user's report of 2026-10-25:
// GAME OPTIONS flashed the original THUG2 menu for a moment). While a cover is on, the last screen drawn
// (ours, or the restyled one) stays on screen with the original's elements hidden, until the target is ready: ours or a
// restyled screen up (every screen is - round NEWUI: an unknown one by the guard's generic menu), the game playing (or a
// tool's own UI, a loading screen); kMaxSeconds at most.
class Cover {
public:
    enum class Over : uint8_t { kNone, kOurs, kRestyled }; // what is drawn meanwhile
    static constexpr float kSettleSeconds = 0.25F;
    static constexpr float kMaxSeconds = 3.0F;
    struct Now {
        bool target_ready_ = false; // ours shown, or a restyled screen up
        bool gameplay = false; // in a level and playing, a tool's UI (the level editor), a loading screen, no level
        const void* screen = nullptr;      // the menu taking the pad events (0: none) - settled when it stays the same
    };
    void kickoff(Over over);
    void halt() { over_ = Over::kNone; }
    // A frame. Returns whether the cover is still on; `why` says why it ended (when it just did).
    bool tick_frame(const Now& now, float dt, const char** why = nullptr);
    [[nodiscard]] bool get_on() const { return over_ != Over::kNone; }
    [[nodiscard]] Over get_drawn() const { return over_; }
    [[nodiscard]] float get_instant() const { return clock_; }

private:
    Over over_ = Over::kNone;
    float clock_ = 0.0F, still_ = 0.0F;
    const void* screen_ = nullptr;
    bool seen_ = false;
};

} // namespace frontend::new_frontend
