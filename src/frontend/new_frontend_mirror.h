#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "frontend/new_frontend_model.h"
#include "game/skate/front_end_models.h"

// NOT ORIGINAL - the new front end's restyled original screens (ours; see new_frontend.h, phase 3): the original
// screens the new front end doesn't replace - a level's pause menu (pause_vmenu: its items as the game made them for
// the mode, the overlay's among them, in the pause design - never a menu of ours handing presses on), the game's dialog boxes (create_snazzy_dialog_box: every "QUIT? Are you
// sure?", warning, error and info box), the skater select (select_skater_hmenu) and plain menu lists (the game options'
// sub-menus, YOUR OPTIONS, high scores, cutscenes...) - drawn in the B+C look over the original, whose screen elements
// are hidden (root_window scaled to 0, as the pause menu's). The original stays in charge: the keyboard and the
// controllers go on reaching its menu (its own scripts move, choose and go back), and what is drawn is read from it each
// frame - its title, its items' text, its menu's selected index. The mouse: our rows step the original menu's
// selection with its own pad events and choose with pad_choose.
//
// This part is pure (the self-tests run it offline): what was read from the screen tree in, what to draw out.
namespace frontend::new_frontend::mirror {

enum class Kind : uint8_t {
    kNone,      // nothing to restyle (the original as it is, or ours)
    kDialog,    // a dialog box: its title, text and buttons
    kSkaters,   // the skater select: the skaters, the selected one's name and stats (the 3D skater left in view)
    kLinkChain, // a plain vertical menu: its title, its items (label, value), the other words on its screen
    kFreeze,    // a level's pause menu (pause_vmenu): its items, labelled as ours (pause_label), over the game
    kMenu, // a front end roundbar menu (the main menu, Career, STORY / CLASSIC MODE OPTIONS, Create, the skate shop's
           // menu...): its items, in our words, art and notes where the style table has them (menu_item_style)
    kKeyboard, // the on-screen keyboard (a vertical menu of horizontal rows of keys): the text typed, the keys
    kStats,    // the skater's stats (EDIT STATS / STATS: classic_stats_vmenu, the story's sub_vmenu + sub_vmenu2): each
               // stat's value as the game's stars show it, the points left; Left / Right are the game's own
    kGoals, // NOT ORIGINAL (round GOALSUI) - a level's goals: classic mode's end-of-run list and VIEW GOALS (no menu:
            // the screen's own pad handlers continue), the story's VIEW GOALS list (its menu's items are the goals) -
            // the level's name, each goal with its state, the count won
    kCompetition, // NOT ORIGINAL (round C3COMP) - a competition's heat results (the judges' scores, the standings)
                  // and its final results (the place, the medal): no menu - the original's speech box keeps the pad
    kTricks, // NOT ORIGINAL (round FEFIX) - Edit Tricks' lists (a menu of key bindings - read_bindings - or a menu on
             // the screen of one: the trick picker, the specials' categories): a table, the combo (its arrows and
             // buttons) beside the trick, every row in view
    kMessage, // NOT ORIGINAL (round FEFIX) - a screen with no menu worked by its own pad handlers (a heading, its
              // words, a continue prompt: THPS4's pro challenge intro, the controller-unplugged notice): the heading,
              // the words wrapped, the prompt in the hints with its button
    kLevelModels, // NOT ORIGINAL (round CASSETTE) - a ported career's level select of 3D models (THPS3's cassettes - the
                  // engine's game/skate/front_end_models.h): its own pad handlers, the 3D view left clear, the source
                  // screen's panel for the selected level (models_)
    kRecords, // NOT ORIGINAL (round T3CEND2) - a ported career's end-of-run statistics and level records (THPS3's
              // records.qb statistics_screen / Records_screen): its CONTINUE dialog drawn as their tables (records_)
};
const char* kind_name(Kind kind); // "dialog", "skaters", "list", "pause", "menu", "keyboard", "stats", "goals",
                                  // "competition", "tricks", "message", "level models", "records" ("" for None)

// (Kind::LevelModels - round CASSETTE) The selected level as THPS3's cassette menu's panel showed it in career mode
// (THPS3.exe 0x00445480): its name; its stat points got (pips of 5) and its deck; a competition's best medal (1 gold -
// 3 bronze, 0 none), else its goals won of its goals; a locked level's "Level is locked !!!" and what it still needs.
struct ModelsPanel {
    std::string level;
    int stat_points = 0;
    int stat_points_total = 0;
    bool deck_got = false;
    bool competition = false;
    int medal = 0;
    int goals_won = 0;
    int goals_total = 0;
    bool open = true;
    std::string needed;
    ported_career::front_end_models::PanelLook look; // (round CASSETTE2: the source screen's look)
};

// (round CAREERUI) One line of a career's notes in the goals screen's right column: a label and its words ("GOALS", "7 OF
// 9"); `done` drawn in the accent, `struck` struck through (a pro challenge complete, a goal won - THPS4's strike-out),
// a line without words a group's heading.
struct Note {
    std::string label;
    std::string text;
    bool done = false;
    bool struck = false;
    bool wide = false; // (no label: its words across the column, wrapped - a shop item's description)
};

// One child of the menu as read.
struct ItemRead {
    uint32_t id = 0;
    bool focusable = true;          // (not tagged not_focusable, no block_events)
    std::vector<std::string> texts; // its text elements' strings, in tree order (raw: the game's escapes)
    bool graphic_value_ = false;    // a visible sprite in it that isn't a highlight (decoration: bars, icons -
                                    // not a reason to leave the screen as it is)
    int checkbox = -1;              // a checkbox in it (the "checkbox" texture): 1 ticked ("checkmark"), 0 not, -1 none
    bool adjustable = false;        // its value changes with Left / Right (the left_arrow / right_arrow sprites, or a
                                    // slider's up_arrow / down_arrow markers)
    // A slider item (the colour menus' HUE / SAT. / VAL., the scaling menus' bars - sliderbar_add_item): the marker's
    // place on the bar, 0 (left end) .. 1 (right end); -1 not a slider. `slider_hue_`: the bar is the hue's (degrees).
    float slider_at_ = -1.0F;
    bool slider_hue_ = false;
    int slider_kind_ = 0; // which slider: 1 hue, 2 saturation, 3 value, 4 alpha (CAGR), 0 any other bar
    std::string display;  // (the skater select: the profile's display name)
    // NOT ORIGINAL (round NEWUI) - words for what the item does, for an item without words of its own (an icon or a
    // 3D model): its pad_choose handler's `text` / the level it chooses / the handler's name / its own id's name / its
    // picture's (texture) name ("" none).
    std::string action;
    // A stat row (stats_menu_add_item: its id stats_menu_names_<n>): n, the stars lit at full strength (the value), the
    // stars lit at all (the story's: up to what its goals have earned - the ones not yet spent dimmed), its menu
    // (0 the first column, 1 the story's second) and its child index there (-1: not in the menu taking the pad now).
    int stat_index_ = -1;
    int stat_value_ = -1, stat_cap_ = -1;
    int stat_column_ = 0, stat_child_ = -1;
    // NOT ORIGINAL (round EDITTRICKS) - a row that stands for a key binding (the Edit Tricks lists): what the binding
    // does, read from the skater's trick mapping or special slot - the trick's words, and a special's key combo ("":
    // none). Its row's value; the original's text column beside the list is not read for it.
    bool bound_ = false;
    std::string binding_, binding_keys_;
    // NOT ORIGINAL (round CAREERSHOP) - a bought item: its focus / unfocus handler's params carry `bought`, the source
    // game's own mark (THPS4's secrets shop and Secret Gear rows - secrets_menu.qb, edit_skater_menu_add_secret_item -
    // drew those rows green by it). Its row says so (text_tools::kOwned).
    bool owned_ = false;
};

// What the glue read: the menu that takes the pad events now (the deepest focused one) and what is around it.
struct MenuRead {
    bool found = false;
    uint32_t menu_id_ = 0;
    const void* menu_key_ = nullptr; // (its address: a new menu is a new screen - the animations start again)
    bool vertical = true;
    int selected_index_ = -1; // the menu's +0x178 (its children's index)
    std::vector<ItemRead> items;
    // A dialog box: the menu is in dialog_box_container; its title (the menu's first text), its text block's lines.
    bool in_dialog_ = false;
    std::string dialog_title_;
    std::vector<std::string> dialog_lines_;
    // The screen's title (title_text, the themed menus') and the other words on the menu's screen (texts outside the
    // menu, its title and the helper text).
    std::string title;
    std::vector<std::string> extra_texts_;
    // The skater select: the selected skater's name as the original shows it (select_skater_name), the stats.
    std::string skater_name_;
    std::vector<Note> skater_notes_; // (round CAREERUI: a ported career's progress of the skater highlighted)
    std::vector<std::pair<std::string, int>> stats; // (label, value 0-10)
    bool in_level_ = false;                         // (drawn over the game rather than over the front end)
    bool load_skater_ = false; // (round T3LOAD) the skater select takes pad_option - its Load Skater
    bool career_list_ = false;                      // (a ported career is active: its pause list is the source game's, its words stand)
    bool goal_active_ = false;                      // (a goal is running: the pause menu's retry item says which)
    bool graphic_editor_ = false; // Create-A-Graphic is up (its value slider starts at 0, CAS's at 12)
    // The on-screen keyboard: its rows of keys (each key's words; the row's own label for a wide key), the key
    // selected (row, key; -1 none), the text typed so far.
    bool keyboard = false;
    std::vector<std::vector<std::string>> keys;
    int key_row_ = -1, key_col_ = -1;
    std::string entry;
    // The stats screen: its rows in the stats' order (items with stat_index_), the one selected (an index into items),
    // whether a stat is being changed (the story's change_stat_sub_anchor: Left / Right change, Back done), the
    // screen's other words (the points left, the description, the story's goals).
    bool stats_screen_ = false;
    bool stats_editing_ = false;
    int stats_selected_ = -1;
    // NOT ORIGINAL (round FEFIX) - Edit Tricks: the menu's rows are key bindings, or the menu is on a screen with a
    // menu of them (the trick picker); whether its bindings name an extra (double tap) trick - not the lip tricks'.
    bool tricks_ = false;
    bool tricks_extra_ = true;
};

// A screen with no menu as read (round FEFIX): an element worked by its own pad handlers (focused_screen) - its
// screen's words with where they stand and how big they are drawn, its key hint bar's words, which handlers it has.
struct ScreenText {
    std::string text;           // (raw: the game's escapes)
    float y = 0.0F;             // its top on the 640 x 480 layout
    float size = 0.0F;          // its height drawn there (the font's line times its scale)
    const void* block = nullptr; // the text block it is a line of (lines of one block are one paragraph; null none)
    bool after_line_end = false; // (round T3CEND2) a block's line after a line end of its text: a new line, not a wrap
};
struct ScreenRead {
    bool found = false;
    uint32_t id = 0;
    const void* key = nullptr;
    bool in_level_ = false;
    std::vector<ScreenText> texts;
    std::vector<std::string> hints; // (raw: create_helper_text's words - "\m0 = Continue")
    bool choose = false;            // (a pad_choose / pad_start handler)
    bool back = false;              // (a pad_back handler)
};

// What decides whether a list is restyled (the glue fills it from the game).
// (Every screen is restyled - round NEWUI removed the [frontend] restyle_menus / restyle_dialogs /
// restyle_skater_select / restyle_online switches that left kinds of screens as the game drew them.)
struct Policy {
    bool editor = false; // a Create-a-mode's editor is up (CAS, CAT, CAG, park editor, graphics) - its
                         // menus restyled lighter over it (the editor's view shows through)
};

// The menus ours stands for (never restyled: ours is drawn over them, or the player asked for the original).
bool own_menu(uint32_t menu_id);
// A pause menu item's label in our words, by its id ("" for the item's own text): CONTINUE is Resume, QUIT Quit to menu.
const char* pause_label(uint32_t item_id, bool goal_active);

// How a front end menu's item is shown, by the game's item id (the overlay's and the game's): our id (its art -
// levels.json's menu_art / default_art), our label, the line under the list, a note after the label. Null: none - the
// item's own text, the menu's art.
struct ItemStyle {
    const char* our_id_;
    const char* label;
    const char* blurb;
    const char* tag;
    bool heading = false; // (a divider: not a choice - its label over a rule, no number)
};
const ItemStyle* menu_item_style(uint32_t item_id);
// Whether a menu is one of the front end's roundbar menus restyled as Kind::Menu (main_vmenu, newfe_career_vmenu,
// career_options_vmenu, and main_menu - make_new_roundbar_menu's own id: CREATE-A-MODES, the skate shop's menu...).
bool front_end_menu(uint32_t menu_id);

// A goals screen row's state (Kind::Goals): as the game's goal manager has it (game/goals/goal_view.h).
enum class GoalMark : uint8_t { kNone, kOpen, kWon, kWonThisRun, kLocked, kUnseen };

// A key combo's part (Kind::Tricks): a d-pad direction (0 Up, 1 Up-Right ... 7 Up-Left, clockwise; -1 none), a
// button's name (drawn as a key), or words between them (" + ").
struct ComboPart {
    int direction = -1;
    std::string key;
    std::string text;
};
// A text's key combo in parts: its button escapes as directions and keys (the ButtonNamer's words), the rest as text.
std::vector<ComboPart> combo_parts(const std::string& raw);

struct Row {
    std::string label;
    std::string value;
    bool focusable = true;
    bool chooses = true;     // (round CAREERUI: the key does something - a closed level that can't be bought now doesn't)
    int index = 0;           // the menu's child index
    bool adjustable = false; // Left / Right change its value (the mouse clicks its sides)
    // A slider row's track: which (ItemRead::slider_kind_, 0 none) and where the marker stands on it, 0 .. 1.
    int track = 0;
    float track_at_ = 0.0F;
    // (Kind::Menu: the style table's - our id for the art, the line under the list, a note after the label)
    std::string art, blurb, tag;
    // (Kind::Stats: the value 0-10, the stars earned (>= value; the story's), the column - index is -1 for a row of
    // the column not taking the pad)
    int stat_value_ = -1, stat_cap_ = -1, stat_column_ = 0;
    // (Kind::Goals: the goal's state - GoalMark - and its reward points, 0 none)
    GoalMark goal = GoalMark::kNone;
    int reward = 0;
    // (Kind::Goals as a ported career's level list - round CAREERLAYOUT: what a closed level costs, shown in the right
    // column in place of LOCKED - "8 PRO PTS", "$15000" ("" none) -, whether it is cash, and a heading row - the group
    // of levels bought with cash - which has no mark, no number and no key)
    std::string cost;
    bool cost_is_cash = false;
    bool heading = false;
    std::vector<Note> notes; // (round CAREERUI: a ported career's row - what the right column says of it, selected)
    bool struck = false;     // (round CAREERUI: struck through - a won goal in a ported career's VIEW GOALS)
    bool action = false;     // (round CAREERUI2: a career list's row of its game's career menu - Edit Tricks...: its lane)
    bool player = false; // (Kind::Competition: the player's row of the standings)
    std::vector<ComboPart> combo; // (Kind::Tricks: the row's key combo, empty none)
};

// (Kind::Records - round T3CEND2) What THPS3's statistics or level records screen showed (ported_career::run_records,
// in the source's order): the run's statistics (label, value) and its best combo's tricks; the level's high scores and
// best combos (rank, initials, value) and its four longest (label, initials, value) - each marked when the run made it.
struct RecordRow {
    std::string label;
    std::string initials;
    std::string value;
    bool fresh = false;
};
struct RecordsPanel {
    bool level_records = false; // (the level records screen, else the statistics)
    std::string level;          // the level's name
    std::vector<RecordRow> statistics;
    std::vector<std::string> best_combo_tricks; // (raw: the game's escapes)
    std::vector<RecordRow> high_scores;
    std::vector<RecordRow> best_combos;
    std::vector<RecordRow> longest;
};

struct View {
    Kind kind = Kind::kNone;
    const void* key = nullptr; // (the menu read: a change restarts the rows' animations)
    std::string title;
    std::vector<std::string> lines; // a dialog's text (wrapped by the drawing); a list's other words
    std::vector<Row> rows;
    int selected = -1;       // an index into rows (-1: none)
    bool horizontal = false; // (the skater select: Left / Right move)
    std::string big_name_;   // the skater select's name; a list's selected label
    std::vector<std::pair<std::string, int>> stats;
    bool over_game_ = false;
    // A colour menu (HUE / SAT. / VAL. all there): the colour's values as the game holds them - hue in degrees,
    // saturation and value in percent (the markers' places turned back into the numbers).
    bool has_colour_ = false;
    bool editor = false; // (an editor's: drawn lighter over its view)
    float hue = 0.0F, sat = 0.0F, val = 0.0F;
    // (Kind::Keyboard: the keys, the one selected, the text typed)
    std::vector<std::vector<std::string>> keys;
    int key_row_ = -1, key_col_ = -1;
    std::string entry;
    std::string why; // (kind None: why nothing is shown yet - for the log)
    // (Kind::Menu: the menu's own art id - the item's when it has none -, its kicker, the main menu - its kicker,
    // the Continue hint)
    std::string screen_art_, kicker;
    bool main_menu_ = false;
    // (kind None: a menu with nothing to show yet - no items, none with words: the original may still be building it,
    // so its elements stay hidden a few frames before the guard draws it with the generic menu - kFramesUnsettled)
    bool unsettled = false;
    // (Kind::Stats: the points left to spend - -1 not shown -, a stat being changed (the story's), the columns)
    int points = -1;
    bool stats_editing_ = false;
    int stat_columns_ = 1;
    // (Kind::Goals: the goals won and listed - the timed run and the story's "no goals" line not counted -, whether it
    // is the end of a run (the hint continues rather than goes back))
    int goals_won_ = 0, goals_total_ = 0;
    bool goals_end_run_ = false;
    // (Kind::Goals as a ported career's GAME PROGRESS - round CAREERMENU: its rows the career's levels, each with its
    // goals won / listed in place of a state word and LOCKED while closed, then its points; the count the career's)
    bool goals_progress_ = false;
    // (Kind::Goals as a ported career's level list - round CAREERLAYOUT: selectable rows, and the career's figures)
    bool goals_career_ = false;
    std::vector<std::pair<std::string, std::string>> career_figures_;
    // (round CAREERUI: the skater the career is played with, and the screen's own notes - the selected row's go first)
    std::string career_skater_;
    std::vector<Note> career_notes_;
    std::string goals_kicker_;      // (the kicker in place of LEVELS - the shop's; "" none)
    bool load_skater_hint_ = false;  // (round T3LOAD: Kind::kSkaters - its Load Skater hint, the screen takes pad_option)
    bool goals_select_hint_ = false; // (an open row's key selects - the shop's lists - rather than plays)
    bool goals_uncounted_ = false;   // (round T4GOALS4: no count of the goals won - a career whose game's list had none)
    // (Kind::Competition: its rows the standings - name, points; the heat judged (1-3), the five judges' scores and
    // which count (the three highest), the heat's points - their average -, the final results' place (0 none) and
    // whether it is them)
    int comp_heat_ = 0;
    std::vector<std::pair<int, bool>> comp_judges_;
    int comp_points_ = 0;
    int comp_place_ = 0;
    bool comp_final_ = false;
    // (Kind::Message: the hints - its prompt with its button)
    std::vector<std::string> hints;
    // (Kind::Tricks: the columns' headings - the combo's, the trick's)
    std::vector<std::string> columns_;
    ModelsPanel models_; // (Kind::LevelModels)
    RecordsPanel records_; // (Kind::Records)
};

// The colour a HSV the game stores (hue degrees, saturation / value percent) shows on the skater: the game's HSV -> RGB
// (the same sector formula as the texture code's), as the part's vertex colour - which multiplies the texture with 0.5
// neutral, so shown doubled (clamped) as a colour on a white texture. rgb 0 .. 1.
// A skater colour as the CAS menus hold it: hue in degrees, saturation and value in percent.
struct Hsv {
    float hue;
    float sat;
    float val;
};
void skater_colour(const Hsv& colour, std::span<float, 3> rgb);

// The game's text escapes made plain: \n (a line end: a space, or kept with `newlines`), \c<x> (a colour) dropped,
// \b<x> / \m<x> (a button) the key's name as the game spells it (ButtonNamer; dropped without one), \_ a space, \\ a
// backslash; spaces collapsed and trimmed.
std::string clean_text(const std::string& raw, bool newlines = false);
// A button tag of a text: its letter (b / B / m / M) and its digit.
struct ButtonTag {
    char tag;
    char digit;
};
// How a button tag is spelled: the glue sets it to the game's own (the key a button is on, Up / Down / Left / Right for
// the arrow glyphs); null: buttons dropped (the self-tests).
using ButtonNamer = std::string (*)(ButtonTag tag);
void set_button_namer(ButtonNamer namer);

// The view for what was read. Kind None only while the menu has nothing to show yet (View::unsettled: no items, none
// with words): the original may still be building it.
// (round CAREERFE) A screen whose rows are drawn in lanes side by side while its menu is one list (a career's level
// list and its game's career menu rows - Row::action): the first row of the second lane, the rows' count when the
// screen has one lane. The drawing and the keys read the same split.
int lane_split(const View& view);
// The row Left (`direction` -1) / Right (1) reaches from the selected row on a screen of lanes: the nearest focusable
// row of the lane beside it, at the same place down the lane or the one nearest it; -1 when there is none (one lane, the
// last lane that way).
int lane_neighbour(const View& view, int direction);

View get_build(const MenuRead& read, const Policy& policy);
// The guard's view (round NEWUI): a menu the new front end doesn't know, or one that stayed unsettled - drawn as the
// generic menu (a plain list: its title, every item - in its own words, else the words of what it does -, the
// screen's other words), never as the game drew it.
View get_generic(const MenuRead& read, const Policy& policy);

// A screen with no menu (Kind::Message): its words in reading order (top to bottom; a text block's lines one
// paragraph; a word repeated - a drop shadow's copy - once), the biggest the title, the words above it the kicker, the
// rest the text; its key hint bar's words as hints in the front end's spelling ("A = Continue" -> "A Continue"), else
// Continue on A when it has a choose handler; Back on B when it has a back handler the hints don't name.
View get_message(const ScreenRead& read);

// A goals screen (Kind::Goals): one goal as read (the glue reads them from the goal manager).
struct GoalRead {
    std::string text; // (raw: the game's escapes)
    GoalMark mark = GoalMark::kOpen;
    int reward = 0;
    int index = -1;       // the menu's child index (the story's list; -1: no menu - classic's)
    bool focusable = true;
    bool chooses = true;  // (Row::chooses)
    std::string value;    // (the progress screen: shown in place of the state word - "3/9", a level's goals; "" none)
    std::string cost;     // (a career's level list: see Row::cost)
    bool cost_is_cash = false;
    bool heading = false;
    std::vector<Note> notes; // (round CAREERUI)
    bool struck = false;
    bool action = false; // (round CAREERUI2: Row::action)
};
struct GoalsRead {
    std::string level; // the level's name ("" none)
    std::vector<GoalRead> goals;
    int selected = -1;  // an index into goals (-1: none)
    bool end_run = false;
    bool in_level = true;
    // (a career's GAME PROGRESS - round CAREERMENU: `level` the career's title, `goals` its levels and points; the
    // count its goals won / listed - not the rows')
    bool progress = false;
    int won = 0, total = 0;
    // (a ported career's level list - round CAREERLAYOUT: the same rows, selectable; `level` the career's title; its
    // totals as figures on the screen's right - CASH, PRO PTS, STAT PTS -, each a (label, value) pair)
    bool career = false;
    std::vector<std::pair<std::string, std::string>> figures;
    std::string skater;       // (round CAREERUI: View::career_skater_)
    std::vector<Note> notes;  // (View::career_notes_)
    std::string kicker;       // (View::goals_kicker_)
    bool select_hint = false; // (View::goals_select_hint_)
    bool uncounted = false;   // (View::goals_uncounted_)
};
View get_goals(const GoalsRead& read);

// A competition's screen (Kind::Competition) as read from the game's competition (modules::Contest).
struct CompetitionRead {
    std::string level; // the level's name ("" none)
    int heat = 0;      // the heat judged last (1-3)
    std::vector<std::pair<int, bool>> judges; // each judge's score, whether it counts
    int points = 0;
    struct Standing {
        std::string name; // (raw: the game's escapes)
        int points = 0;
        bool player = false;
    };
    std::vector<Standing> standings; // first place first
    int place = 0;                   // the player's
    bool final = false;              // the final results (after the third heat)
};
View get_competition(const CompetitionRead& read);

// The view held over a few frames: a screen comes up once it has been there kFramesToShow frames in a row (no flicker
// while the original builds its screens one element at a time; the pause menu, made in one go, at once) and goes once
// it has been gone kFramesToHide in a row;
// the rows' selection animations.
constexpr int kFramesToShow = 2;
constexpr int kFramesToHide = 3;
// How long a menu kept unsettled (View::unsettled) stays hidden before the guard draws it with the generic menu.
constexpr int kFramesUnsettled = 10;
class Tracker {
public:
    // A frame: what Build said now. Returns whether a view is up.
    bool tick_frame(const View& now, float dt);
    [[nodiscard]] bool get_up() const { return up_dir_; }
    [[nodiscard]] const View& get_shown() const { return camera_view_; }
    [[nodiscard]] float row_amount(int row) const;
    // (round GAMEUI) Seconds since the view shown came up - a new screen, not the same one changing (its parts'
    // entrance); how many have come up (the open sound).
    [[nodiscard]] float opened() const { return opened_; }
    [[nodiscard]] int opens() const { return opens_; }
    void get_reset();

private:
    float opened_ = 0.0F;
    int opens_ = 0;
    View camera_view_;
    bool up_dir_ = false;
    int seen_ = 0, gone_ = 0;
    Kind pending_kind_ = Kind::kNone;
    std::vector<RowAnim> rows_;
};

} // namespace frontend::new_frontend::mirror
