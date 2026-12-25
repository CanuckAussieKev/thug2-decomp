// NOT ORIGINAL - the new front end (ours): see new_frontend.h. The glue to the game: when it's up and over which
// original screen, what its menus ask for (hand-offs, levels), the mirror's cover and updates, its ImGui context and
// the per-frame cycle. The pieces (data / widgets / input / automation) are new_frontend_<name>.cpp, sharing new_frontend_internal.h.

#include "frontend/new_frontend.h"
#include "engine/pad_input/input_source.h"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL.h>
#include <utility>
#include <array>
#include "base/core/checksums.h"
#include "game/front_end/front_end.h"
#include "game/skate/play_trackers.h"
#include "engine/ui/ui_backend.h"
#include "engine/ui/menu_reading.h"
#include "game/front_end/menu_pad_event.h"
#include "frontend/new_frontend_draw.h"
#include "frontend/new_frontend_game.h"
#include "frontend/new_frontend_mirror.h"
#include "frontend/new_frontend_model.h"
#include "frontend/new_frontend_options.h"
#include "engine/config/ini_text.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_live.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_state.h"
#include "frontend/new_frontend_text.h"
#include "engine/file/boot_files.h"
#include "engine/file/data_overlay.h"
#include "engine/ext/extension.h"
#include "game/front_end/start_level.h"
#include "game/goals/goal_view.h"
#include "game/online/level_gate.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/sys/editor_mode.h"
#include "game/skate/front_end_models.h"
#include "game/skate/ported_career.h"
#include "game/skate/ported_career_story.h"
#include "game/skate/resident_front_end.h"
#include "game/skate/skate_module.h"
#include "engine/pad_input/input_event.h"
#include "platform/boot_splash.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"
#include "imgui.h"
#include "engine/gfx/loading_bar_cfuncs.h"
#include "base/core/parse_number.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/engine_parts.h"
#include "frontend/new_frontend_internal.h"
#include "frontend/new_frontend_style.h"
#include "frontend/new_frontend_skater.h"

namespace frontend::new_frontend {
// What the source file's anonymous namespace held that its pieces share (new_frontend_internal.h): visible as it was.
// (In each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::new_frontend

namespace frontend::new_frontend {
namespace {

constexpr int kMaxLoggedFrames = 20;            // the frames a log line is written for

constexpr int kPolicyFrames = 30;
constexpr std::size_t kDecisionKeySize = 96;

constexpr float kEditOpenTimeoutSeconds = 60.0F;
constexpr int kEditSettleFrames = 90;
constexpr int kEditPauseMenuFrames = 120;
constexpr int kEditChooseFrames = 20;
constexpr float kMaxFrameSeconds = 0.25F;
constexpr float kGuardSeconds = 2.0F;
constexpr float kLevelStartTimeoutSeconds = 30.0F;


} // namespace
namespace internal {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

} // namespace internal
namespace {

constexpr uint32_t kSkater = 0x5B8AB877;       // Skater (the local skater's alias)

} // namespace
namespace internal {

// --- the game's state ---

// The level loaded: its load script's checksum (the skate module's +0x378; load_mainmenu in the front end).
uint32_t current_load_state() { return modules::Skate::sole() ? modules::Skate::sole()->level() : 0; }
bool in_front_end() { return current_load_state() == kLoadMainMenu; }
// (round FEHOME) The screens drawn over the level: in a level, or in the front end when its level is shown behind them
// (its level structure's front_end_backdrop - THUG2's front end at home in a ported career's skate shop)
bool screens_over_level()
{
    return !in_front_end() || ported_career::resident_front_end::shows_level_behind_screens(current_load_state());
}
// The skate module's career (+0x20; null before the module is up).
objects::RiderStoryProgress* get_career() { return modules::Skate::sole() ? modules::Skate::sole()->career().get() : nullptr; }
modules::FrontEnd* the_front_end() { return modules::front_end_instance().get(); }

} // namespace internal
namespace {

bool get_paused() { return (the_front_end() != nullptr) && the_front_end()->is_paused(); }
bool loading_screen_up()
{
    return render::loading_screen_shown() != 0 || render::renderer().loading_bar_timer() != 0 ||
           static_cast<uint8_t>(render::engine_parts().loading_screen_up()) != 0;
}

} // namespace
namespace internal {

bool is_script(uint32_t name)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    return (symbol != nullptr) && symbol->type() == script::QbValueKind::kScriptBody;
}

// A script integer by name (-1: none).
int script_integer(const std::string& name)
{
    if (name.empty()) {
        return -1;
    }
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name_hash(name.c_str()));
    return symbol && symbol->type() == script::QbValueKind::kInteger ? symbol->value().integer() : -1;
}

const char* get_state_name(State state)
{
    switch (state) {
    case State::kIdle:
        return "idle";
    case State::kShown:
        return "shown";
    case State::kAway:
        return "away";
    case State::kLaunching:
        return "launching";
    }
    return "?";
}

NewFrontendState& new_frontend_state()
{
    static core::NoDestroy<NewFrontendState> state;
    return state.get();
}

Menu& menu_state()
{
    static Menu value;
    return value;
}

StickRepeat& stick_repeat()
{
    static core::NoDestroy<StickRepeat> state;
    return state.get();
}

} // namespace internal
namespace {

// NOT ORIGINAL grouping - the menus' last tick and whether this frame ticked (were globals). Made on first use, never
// destroyed (menu_tick()).
struct MenuTick {
    std::chrono::steady_clock::time_point last_tick_;
    bool ticked_ = false;
};

MenuTick& menu_tick()
{
    static core::NoDestroy<MenuTick> state;
    return state.get();
}

// The Level Editor chosen on the Create screen: the level loads, then Start pauses it and the pause menu's LEVEL
// EDITOR opens the editor (as -edit does - game/front_end/start_level.h).
enum class Edit : uint8_t { kDisengaged, kWaitLevel, kWaitPause };
// NOT ORIGINAL grouping - the options being edited: the session, its time and presses, the values at its start, a
// pending restart, the note (were globals). Made on first use, never destroyed (edit_session()).
struct EditSession {
    Edit edit_ = Edit::kDisengaged;
    float edit_time_ = 0.0F;
    int edit_frames_ = 0;
    int edit_presses_ = 0;
    // The options' state: whether each waits for the next start ("pending" - the settings model's
    // config::waits_for_restart; read again with the values; empty until the first read).
    std::vector<bool> restart_pending_;
    std::string options_note_;
};

EditSession& edit_session()
{
    static core::NoDestroy<EditSession> state;
    return state.get();
}

// --- the session in a level (the pause menu's panel) ---

struct SessionState {
    uint32_t level = 0;
    float seconds = 0.0F;
    int best_combo_ = 0;
    std::set<std::string> gaps_landed_;
    int gaps_total_ = 0;
    level_editor::play_test::ComboTracker combo;
    level_editor::play_test::GapTracker gaps;
};
SessionState& session_state()
{
    static SessionState value;
    return value;
}

void update_session(float dt)
{
    const uint32_t level = current_load_state();
    if (level != session_state().level) {
        session_state() = SessionState{};
        session_state().level = level;
    }
    if ((level == 0U) || level == kLoadMainMenu || get_paused() || (ext::game_owner() != nullptr)) {
        return;
    }
    auto* skater = core::down_cast<objects::GameEntity>(objects::find_object(kSkater));
    if (!skater) {
        return;
    }
    session_state().seconds += dt;
    // The combo's points pending (the score's pot times its multiplier - game/skate/play_trackers.h), bails.
    const bool bailing = level_editor::play_test::skater_bailing(skater);
    const int pending = level_editor::play_test::combo_points_pending(skater);
    level_editor::play_test::ComboEnd end;
    if (session_state().combo.tick_frame(pending, bailing, &end) && end.landed) {
        session_state().best_combo_ = std::max(session_state().best_combo_, end.points);
    }
    // The gaps (the skate module's checklist: the level's).
    const std::vector<level_editor::play_test::GapRead> read = level_editor::play_test::read_level_gaps();
    session_state().gaps_total_ = static_cast<int>(read.size());
    for (const level_editor::play_test::GapChange& change : session_state().gaps.tick_frame(read)) {
        if (change.kind == level_editor::play_test::GapChange::Kind::kLanded) {
            session_state().gaps_landed_.insert(change.name);
        }
    }
}

// --- the pictures ---

struct CachedArt {
    paint::Art art;
    uint32_t used = 0;
    bool failed = false;
};
std::map<std::string, CachedArt>& art_state()
{
    static std::map<std::string, CachedArt> value;
    return value;
}
uint32_t& art_clock()
{
    static uint32_t art_clock{0};
    return art_clock;
}
constexpr size_t kArtCached = 10;

void free_art()
{
    for (auto& [name, cached] : art_state()) {
        ui_backend::release_texture(cached.art.texture);
    }
    art_state().clear();
}

// The image file as a texture (ui_backend::load_picture).
paint::Art load_image_file(const std::string& name)
{
    const ui_backend::Picture picture = ui_backend::load_picture(name, 1);
    return {.texture = picture.texture, .width = picture.width, .height = picture.height, .bottom_up_ = picture.bottom_up};
}

// A picture from the cache (`key` its entry), made by `load` when it isn't there.
template <typename Load>
paint::Art cached_art(const std::string& key, const std::string& image, Load load)
{
    auto it = art_state().find(key);
    if (it == art_state().end()) {
        if (art_state().size() >= kArtCached) {
            auto oldest = art_state().begin();
            for (auto i = art_state().begin(); i != art_state().end(); ++i) {
                if (i->second.used < oldest->second.used) {
                    oldest = i;
                }
            }
            ui_backend::release_texture(oldest->second.art.texture);
            art_state().erase(oldest);
        }
        CachedArt cached;
        cached.art = load();
        cached.failed = (cached.art.texture == 0U);
        if (cached.failed) {
            get_log("new front end: no picture images\\%s.img.xbx", image.c_str());
        }
        it = art_state().emplace(key, cached).first;
    }
    it->second.used = ++art_clock();
    return it->second.art;
}

paint::Art art_for(const std::string& image)
{
    return cached_art(image, image, [&image] { return load_image_file(image); });
}

// (round CASSETTE3) A sprite's picture with its colour scale in its texels (ui_backend::load_sprite) - cached with the
// pictures, one entry for each scale.
paint::Art sprite_for(const std::string& image, const std::array<float, 3>& scale)
{
    const std::string key = image + "|" + std::to_string(std::get<0>(scale)) + "," + std::to_string(std::get<1>(scale)) +
                            "," + std::to_string(std::get<2>(scale));
    return cached_art(key, image, [&image, &scale] {
        const ui_backend::Picture picture = ui_backend::load_sprite(image, scale);
        return paint::Art{.texture = picture.texture, .width = picture.width, .height = picture.height,
                          .bottom_up_ = picture.bottom_up};
    });
}

// --- the options ---

void load_option_values()
{
    const std::string text = read_text(ini_path());
    const std::vector<options::Spec>& specs = options::get_specs();
    std::vector<int> choices(specs.size());
    const bool first = edit_session().restart_pending_.empty();
    if (first) {
        const std::string problems = options::check_tables();
        if (!problems.empty()) {
            get_log("new front end: the options' tables are wrong:\n%s", problems.c_str());
        }
    }
    // (round LIVELOOK: a graphics group at a named level shows that level's values - settings_levels.h follow_levels)
    const config::IniValues values = config::levels::follow_levels(config::ini_values(text));
    edit_session().restart_pending_.assign(specs.size(), false);
    for (size_t i = 0; i < specs.size(); ++i) {
        const options::Spec& spec = core::at(specs, i);
        std::string value;
        bool present = options::ini_get(text, {.section = spec.section, .key = spec.key}, &value);
        if (std::string_view(spec.section) == build_info::kGraphics && config::levels::level_keyed(spec.key)) {
            const auto followed = values.find(config::ini_slot(spec.section, spec.key));
            present = followed != values.end();
            value = present ? followed->second : std::string();
        }
        // (the graphics levels and the look: a group at a named level has that level's values - followed above)
        const int level = options::level_choice(spec, values);
        core::at(choices, i) = level >= 0 ? level : options::choice_of(spec, value, present);
        // ("Restart to apply": what the settings model says waits for the next start - a start-up setting changed)
        const int setting = config::find(spec.section, spec.key);
        if (setting >= 0 && core::at(config::settings(), setting).apply != config::Apply::kPreset) {
            core::at(edit_session().restart_pending_, i) =
                config::waits_for_restart(core::at(config::settings(), setting), values, nullptr);
        }
    }
    menu_state().set_option_values(choices);
    // (each row as the settings model has it with this machine's capabilities: greyed with its reason, set by another,
    // a conflict - and the choices possible here)
    config::Inputs inputs = config::current_inputs();
    inputs.ini = values;
    menu_state().set_option_states(options::row_states(config::resolve(inputs), choices));
}

// (round CS) A changed setting put to use the one way every change takes (engine/config/settings_live.h: written, then
// its owner puts it to use - at once, by loading the level again once the game is resumed, or at the next start; what
// waits for the next start is marked "Restart to apply" as the values are read back - load_option_values).
// `changes` ([setting index, value]) written and put to use, the screen's values read back.
void write_options(const std::vector<std::pair<int, std::string>>& changes, const char* label)
{
    const config::live::Result result = config::live::set_all(changes);
    if (!result.ok && result.text.starts_with("couldn't write")) {
        get_log("new front end: options - %s: %s", label, result.text.c_str());
        edit_session().options_note_ = text_tools::kCouldntSave;
        return;
    }
    edit_session().options_note_.clear();
    for (const auto& [index, written] : changes) {
        const config::Setting& set = core::at(config::settings(), index);
        get_log("new front end: options - [%s] %s=%s", set.section, set.key, written.c_str());
    }
    if (!result.text.empty()) {
        get_log("new front end: options - %s", result.text.c_str());
    }
    load_option_values();
}

// The guided setup's step shown (kNone: the setup done - the Graphics tab again).
void guided_show(options::GuidedStep step)
{
    menu_state().set_guided(step, step == options::GuidedStep::kNone
                                      ? std::vector<options::GuidedChoice>{}
                                      : options::guided_choices(step, config::current_inputs().caps));
}

void apply_option(const ActStep& action)
{
    const int option = action.option;
    const int choice = action.value;
    const std::vector<options::Spec>& specs = options::get_specs();
    if (option < 0 || std::cmp_greater_equal(option, specs.size())) {
        return;
    }
    const options::Spec& spec = core::at(specs, option);
    const std::string text = read_text(ini_path());
    // (a setting writes its own key; a group's level, the look and a Graphics setting also the keys that follow from the
    // values - new_frontend_options.h writes_for)
    const std::vector<std::pair<int, std::string>> changes =
        options::writes_for(option, choice, config::ini_values(text), config::current_inputs().caps);
    if (changes.empty()) {
        load_option_values();
        return;
    }
    write_options(changes, spec.label);
}

} // namespace

void refresh_level_views()
{
    if (menu_state().levels_purpose() != LevelsFor::kGame) { // (the game's own select: its locks are its items')
        menu_state().set_views(get_views(menu_state().levels_purpose() == LevelsFor::kNet));
    }
}

namespace {

// --- the state machine ---

void change_phase(State state)
{
    if (new_frontend_state().state_ == state) {
        return;
    }
    get_log("new front end: %s -> %s%s%s", get_state_name(new_frontend_state().state_), get_state_name(state),
            state == State::kShown ? " over the " : "",
            state == State::kShown ? game_screens::anchor_name(new_frontend_state().anchor_) : "");
    const bool was_up = new_frontend_state().state_ == State::kShown || new_frontend_state().state_ == State::kLaunching;
    const bool up = state == State::kShown || state == State::kLaunching;
    if (was_up && !up) {
        new_frontend_state().guard_ = true;
        new_frontend_state().guard_time_ = 0.0F;
    }
    new_frontend_state().state_ = state;
    new_frontend_state().state_time_ = 0.0F;
    new_frontend_state().events_.clear();
    stick_repeat().repeat_ = {};
}

// The original's elements hidden (or shown again): the game's own hide_root_window / unhide_root_window (root_window
// scaled to 0 / 1) and root_window's alpha 0 / 1 at once - scaled to 0 alone, some elements still left marks: specks
// behind the restyled dialogs and a thin bar at the top centre of the pause screens (pause_menu_gradient's sprite
// squeezed to a line) - the user's report of 2026-10-25. An element's alpha is its parents' times its own, so nothing
// under root_window is drawn.
void hide_root(bool hide, bool force = false)
{
    if (hide == new_frontend_state().root_hidden_ && !force) {
        return;
    }
    const char* script = hide ? "hide_root_window" : "unhide_root_window";
    if (!is_script(name_hash(script))) {
        return;
    }
    script::launch_script(name_hash(script), nullptr, nullptr, false, script);
    if (UiWidget* root = game_screens::get_find(name_hash("root_window"))) {
        root->change_opacity(hide ? 0.0F : 1.0F, true);
    }
    new_frontend_state().root_hidden_ = hide;
}

// While ours hides the original's elements, whatever script scales root_window back (create_pause_menu's
// unhide_root_window - a script making the pause menu again, the BMX's toggle, a dialog...) is undone at once: the
// original never shows under ours.
void keep_root_hidden()
{
    if (!new_frontend_state().root_hidden_) {
        return;
    }
    const UiWidget* root = game_screens::get_find(name_hash("root_window"));
    if (!root || (root->aim_point().scale_x_ < kInvisibleThreshold && root->aim_point().alpha < kInvisibleThreshold)) {
        return;
    }
    static int s_logged = 0;
    if (s_logged < kMaxLoggedFrames) {
        ++s_logged;
        get_log("new front end: the original's elements were shown again under ours (a script scaled root_window) - "
                "hidden");
    }
    hide_root(true, true);
}

} // namespace
namespace internal {

MenuMirror& menu_mirror()
{
    static core::NoDestroy<MenuMirror> state;
    return state.get();
}

} // namespace internal
namespace {

bool dialog_up()
{
    bool in_dialog = false;
    active_menu(&in_dialog);
    return in_dialog;
}

// --- a network game's level select ---
// The game's own level select made for a network game (gamemenu_levelselect.qb's create_level_select_menu): from the
// host options' Level item in the front end (create_network_host_options_menu sets in_server_options to 1; a choice
// is level_select_menu_exit, which sets the network preference "level" - select_host_option - and makes the host
// options again; Back is network_level_select_pad_back), or from a network lobby's CHANGE LEVEL (the host's pause menu,
// in_server_options 0: a choice is level_select_change_level - in a network game ChangeLevel for everyone, with
// show_warning; Back is level_select_menu_exit, the pause menu again). Its levels are the same lists as free skate's
// (level_select_get_section_list: only the edited levels' section left out - never in our data), its locks the
// seen flags (level_select_should_use_seen_flags: not a career). Ours takes it while it is up with nothing over it:
// level_select_anchor and its level_menu there, neither the created park's menu nor the pre-made parks' list (the
// game's own, for CREATED PARK), no dialog. The original select stays under ours, hidden, until its own scripts take
// it down.
// The game's level select up with nothing over it (any mode): level_select_anchor and its level_menu there, neither the
// created park's menu nor the pre-made parks' list (the game's own, for CREATED PARK), no dialog.
bool level_select_screen_up()
{
    if ((current_load_state() == 0U) || loading_screen_up()) {
        return false;
    }
    if (!game_screens::get_find(name_hash("level_select_anchor")) || !game_screens::get_find(name_hash("level_menu"))) {
        return false;
    }
    if (game_screens::get_find(name_hash("created_park_menu")) ||
        game_screens::get_find(name_hash("premade_park_menu"))) {
        return false;
    }
    return !dialog_up();
}

bool net_level_select_up()
{
    if (!new_frontend_state().catalogue_ok_ || new_frontend_state().catalogue_.sections().empty()) {
        return false;
    }
    if (script_integer("in_server_options") != 1 && !game_screens::net_session()) {
        return false;
    }
    return level_select_screen_up();
}

// --- the game's own level select (round NEWUI) ---
// Any other time the game makes its level select (gamemenu_levelselect.qb's create_level_select_menu - a story's or a
// classic career's CHANGE LEVEL from the pause menu, the front end's without levels.json, a network game's without
// it): ours over it from its first frame, its levels read from the game's own items - each sign's pad_choose
// parameters (level_select_menu_add_item: the level's level_info - text, level -, a locked one's callback
// level_select_invalid_choice), the classic brackets' columns flattened in order - so the mode's own list and locks are
// what is shown. A choice is that item chosen (its own pad_choose: level_select_valid_choice and the callback the mode
// gave it); Back is the select's own back (level_menu's pad_back).

// The level select's items under `element` (its signs; a classic bracket's VMenu holds two): those with a choose
// handler, in order.
void collect_level_items(UiWidget* element, std::vector<UiWidget*>* out, int depth)
{
    constexpr int kMaxDepth = 3;
    for (UiWidget* child = first_child(element); child && depth < kMaxDepth; child = get_next(child)) {
        if (choose_handler(child).params != nullptr) {
            out->push_back(child);
        } else if (menu_reading::is_menu(child)) {
            collect_level_items(child, out, depth + 1);
        }
    }
}

// The game's level select read into game_levels_ (one section, named for the mode). False when it has no levels.
bool read_game_levels()
{
    NewFrontendState& state = new_frontend_state();
    state.game_levels_ = Catalogue{};
    state.game_level_items_.clear();
    std::vector<UiWidget*> items;
    if (UiWidget* menu = game_screens::get_find(name_hash("level_menu"))) {
        collect_level_items(menu, &items, 0);
    }
    Section section;
    section.id = "game";
    const std::string mode = game_screens::active_ruleset_label();
    section.tab = mode == "classic" ? text_tools::kTitleClassic : (mode == "career" ? text_tools::kTitleStory : text_tools::kLevelsTab);
    section.title = section.tab;
    SectionView view;
    static const uint32_t kInvalidChoice = name_hash("level_select_invalid_choice");
    for (size_t i = 0; i < items.size(); ++i) {
        script::Struct* params = choose_handler(core::at(items, i)).params;
        uint32_t level = 0;
        params->read_hash_value("level", &level, 0);
        uint32_t callback = 0;
        params->read_hash_value("level_callback_script", &callback, 0);
        const bool locked = callback == kInvalidChoice || !menu_reading::item_focusable(core::at(items, i));
        StageMap stage;
        bool known = false;
        for (const Section& data : state.catalogue_.sections()) {
            for (const StageMap& listed : data.levels) {
                if (!known && level != 0 && name_hash(listed.load.c_str()) == level) {
                    stage = listed;
                    known = true;
                }
            }
        }
        const char* text = nullptr;
        params->fetch_text("text", &text, 0);
        const std::string words = text ? mirror::clean_text(text) : std::string();
        if (!known) {
            const char* load = level != 0 ? script::look_up_hash_name(level) : nullptr;
            std::array<char, kDecisionKeySize> fallback{};
            if (level != 0) {
                text::format_to(fallback, "0x%08X", level);
            } else {
                text::format_to(fallback, "item%zu", i);
            }
            stage.load = load ? load : fallback.data();
            stage.name = words;
        }
        // (a level the game hides while locked - "??????????", or no words - shows as locked)
        if (stage.name.empty() || (locked && words.find_first_not_of("? ") == std::string::npos)) {
            stage.name = text_tools::kLocked;
        }
        for (const StageMap& earlier : section.levels) {
            if (_stricmp(earlier.load.c_str(), stage.load.c_str()) == 0) {
                stage.load += "#" + std::to_string(i); // (the same level twice: each row its own id)
            }
        }
        view.levels.push_back(static_cast<int>(section.levels.size()));
        view.locked.push_back(locked);
        view.why.emplace_back();
        section.levels.push_back(std::move(stage));
        state.game_level_items_.push_back(id_of_element(core::at(items, i)));
    }
    if (section.levels.empty()) {
        return false;
    }
    state.game_levels_.sections().push_back(std::move(section));
    state.game_views_ = {std::move(view)};
    return true;
}

mirror::Policy mirror_policy()
{
    mirror::Policy policy;
    const std::string mode = game_screens::active_ruleset_label();
    // (round T3CAS4: Create-a-Skater is up while its page tabs are - mainmenu_cas.qb build_cas_category_menu makes
    // cas_category_anchor with the CAS skater and camera, its exits take it away: its skater is seen through the
    // menus, as in every Create-a-mode, not covered by the front end's art)
    policy.editor = menu_mirror().left_original_ != nullptr || mode == "parkeditor" || mode == "creategoals" ||
                    script_integer("in_cat_preview_mode") == 1 ||
                    game_screens::get_find(name_hash("cas_category_anchor")) != nullptr;
    return policy;
}

// --- the goals screens (round GOALSUI) ---

mirror::GoalMark goal_mark(goals::view::GoalState state)
{
    switch (state) {
    case goals::view::GoalState::kOpen:
        return mirror::GoalMark::kOpen;
    case goals::view::GoalState::kWon:
        return mirror::GoalMark::kWon;
    case goals::view::GoalState::kWonThisRun:
        return mirror::GoalMark::kWonThisRun;
    case goals::view::GoalState::kLocked:
        return mirror::GoalMark::kLocked;
    case goals::view::GoalState::kUnseen:
        return mirror::GoalMark::kUnseen;
    }
    return mirror::GoalMark::kNone;
}

// (round CAREERRESET) A goal a ported career rewarded before, reset and open again: "Replay" in place of its reward
// (the goal's row as an open one: its rewards won't be given again). Locked: its LOCKED stays.
std::string replay_value(const goals::view::GoalLine& line)
{
    return line.won_before && line.state != goals::view::GoalState::kLocked ? text_tools::kGoalReplay : "";
}

// Each goals screen's decision and its goals logged once (a change of a goal's state logged again).
void log_goals(const char* which, const mirror::View& view)
{
    std::string key = std::string("goals ") + which + " " + std::to_string(view.goals_won_) + "/" +
                      std::to_string(view.goals_total_);
    if (menu_mirror().mirror_logged_ == key) {
        return;
    }
    menu_mirror().mirror_logged_ = key;
    get_log("new front end: restyled - the goals screen (%s) \"%s\", %d/%d won, %zu rows%s", which, view.title.c_str(),
            view.goals_won_, view.goals_total_, view.rows.size(), view.goals_end_run_ ? ", the end of a run" : "");
    for (const mirror::Row& row : view.rows) {
        const char* state = "";
        switch (row.goal) {
        case mirror::GoalMark::kOpen:
            state = "open";
            break;
        case mirror::GoalMark::kWon:
            state = "won";
            break;
        case mirror::GoalMark::kWonThisRun:
            state = "won this run";
            break;
        case mirror::GoalMark::kLocked:
            state = "locked";
            break;
        case mirror::GoalMark::kUnseen:
            state = "unseen";
            break;
        case mirror::GoalMark::kNone:
            state = "-";
            break;
        }
        std::string reward = row.reward > 0 ? " (+" + std::to_string(row.reward) + ")" : std::string();
        if (!row.value.empty()) {
            reward += " [" + row.value + "]";
        }
        get_log("new front end:   goal \"%s\" - %s%s", row.label.c_str(), state, reward.c_str());
    }
}

// Classic mode's goals screen (classic_mode_view_goals - the end of a run, or VIEW GOALS from the pause menu): its root
// view_goals_root in a game mode with classic's rules, no menu of its own (the story's VIEW GOALS shares the root's id -
// its list view_goals_vmenu, its goal's details with another menu).
// Its goals are the goal manager's (goals::view::read_run_goals: as the script lists them); its keys stay its own pad
// handlers (pad_choose / pad_back: classic_mode_view_goals_exit).
bool classic_goals_up()
{
    return game_screens::get_find(name_hash("view_goals_root")) != nullptr &&
           game_screens::get_find(name_hash("view_goals_vmenu")) == nullptr && game_screens::classic_rules();
}

mirror::View classic_goals_view()
{
    mirror::GoalsRead read;
    read.level = goals::view::level_name();
    read.end_run = script_integer("classic_mode_in_end_run_sequence") == 1;
    read.in_level = true;
    for (const goals::view::GoalLine& line : goals::view::read_run_goals()) {
        read.goals.push_back({.text = line.text, .mark = goal_mark(line.state), .reward = 0, .index = -1,
                              .focusable = false, .value = replay_value(line)});
    }
    mirror::View view = mirror::get_goals(read);
    log_goals("classic", view);
    return view;
}

// The story's VIEW GOALS list (view_goals_menu_build_list: view_goals_vmenu, its items' ids the goals'): the list as
// read (its rows, the selection - its menu keeps the keys), each goal's state and reward from the goal manager.
mirror::View story_goals_view(const mirror::MenuRead& read, const mirror::View& list)
{
    mirror::GoalsRead goals;
    goals.level = goals::view::level_name();
    goals.in_level = read.in_level_;
    const std::optional<ported_career::CareerProgress> in_career = ported_career::read_progress();
    const bool career = in_career.has_value();
    if (career) {
        goals.skater = in_career->skater;
        goals.uncounted = !ported_career::view_goals_counted(); // (round T4GOALS4)
    }
    for (size_t i = 0; i < list.rows.size(); ++i) {
        const mirror::Row& row = core::at(list.rows, i);
        mirror::GoalRead goal{.text = row.label, .mark = mirror::GoalMark::kNone, .reward = 0, .index = row.index,
                              .focusable = row.focusable};
        if (row.index >= 0 && std::cmp_less(row.index, read.items.size())) {
            if (const std::optional<goals::view::GoalLine> line =
                    goals::view::read_goal(core::at(read.items, static_cast<size_t>(row.index)).id)) {
                goal.mark = goal_mark(line->state);
                goal.reward = line->reward;
                goal.value = replay_value(*line);
                if (career) {
                    // (round CAREERUI: THPS4's VIEW GOALS - each goal's record, a won one struck through)
                    const std::string record = line->record.empty() ? "N/A" : line->record;
                    goal.notes.push_back({.label = text_tools::kNoteRecord,
                                          .text = record,
                                          .done = line->state == goals::view::GoalState::kWon});
                    goal.struck = line->state == goals::view::GoalState::kWon;
                    if (goal.struck && !line->record.empty() && line->record != "N/A" && goal.value.empty()) {
                        goal.value = line->record;
                    }
                }
            }
        }
        if (std::cmp_equal(list.selected, i)) {
            goals.selected = static_cast<int>(goals.goals.size());
        }
        goals.goals.push_back(std::move(goal));
    }
    mirror::View view = mirror::get_goals(goals);
    view.key = list.key;
    log_goals("story", view);
    return view;
}

// --- a ported career's level list (round CAREERLAYOUT) ---

// The overlay's newfe_ported_career_menu (vmenu newfe_ported_career_vmenu): one item per level, in the order the list
// shows them - the levels that can be played or still lie ahead in the career's order, then the closed ones bought with
// cash. Drawn as the goals screen's list with its selection: each level its goals won / listed, or - closed - the lock and
// its cost; the career's totals (pro pts, cash) on the right. The items keep the keys (play, unlock, buy); a level's data
// is the career's (ported_career::read_progress), found by its title, the item's words. (round T3CAS4) In the front end
// its game's own career menu rows follow (Change Appearance, Edit Tricks... - the overlay's ported_career_menu_rows): no
// level's state.
std::string upper_ascii(std::string text)
{
    for (char& c : text) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return text;
}

// (round CAREERUI) What the right column says of a career's level (the source games' level screens - THPS3's: goals
// completed, deck, stat points, records, the medal; THPS4's level select and game progress: goals - the main ones until
// the skater turns pro -, gaps, cash icons) and, closed, why - in the source game's words.
std::string count_of(int got, int total) { return std::to_string(got) + "/" + std::to_string(total); }

std::string secs(int hundredths)
{
    const int part = hundredths % 100;
    return std::to_string(hundredths / 100) + (part < 10 ? ".0" : ".") + std::to_string(part) + " " +
           text_tools::kNoteSecs;
}

// THPS3's "1 more goal needed" / "%d more goals needed" (`what`: goal, medal)
std::string plural_needed(int n, const char* what)
{
    return n == 1 ? std::string("1 more ") + what + " needed"
                  : std::to_string(n) + " more " + what + "s needed";
}

// (round B19FIX) A level's goals as its game's level screen counted them - one count for the list's row, its mark and
// the right column: THPS4's level select (gamemenu.qb level_select_menu_add_item: "num_beaten / num_am_goals", or
// num_goals once GoalManager_IsPro), a career without goal tiers (THPS3) all its goals.
struct GoalCount {
    int won = 0;
    int total = 0;
};
GoalCount level_goal_count(const ported_career::CareerProgress& career, const ported_career::LevelProgress& level)
{
    if (level.am_goals_total >= 0 && !career.pro) {
        return {.won = level.am_goals_won, .total = level.am_goals_total};
    }
    return {.won = level.goals_won, .total = level.goals_total};
}

std::vector<mirror::Note> level_notes(const ported_career::CareerProgress& career,
                                      const ported_career::LevelProgress& level)
{
    std::vector<mirror::Note> notes;
    if (!level.open) {
        // (THPS3's cassette menu: "1 more goal needed", "%d more goals needed", the medals' the same; THPS4's level select:
        // the level's PreReq_message, "Buy this level in the secrets shop.", "%i Pro Points to unlock the next level")
        if (level.goals_needed > 0) {
            notes.push_back({.label = text_tools::kNoteLocked,
                             .text = plural_needed(level.goals_needed, "goal")});
        }
        if (level.medals_needed > 0) {
            notes.push_back({.label = notes.empty() ? text_tools::kNoteLocked : "",
                             .text = plural_needed(level.medals_needed, "medal")});
        }
        if (!level.levels_first.empty()) {
            std::string first = level.locked_text;
            if (first.empty()) {
                for (const std::string& title : level.levels_first) {
                    first += (first.empty() ? "Open " : " + ") + title;
                }
            }
            notes.push_back({.label = notes.empty() ? text_tools::kNoteLocked : "", .text = first});
        }
        if (level.in_shop) {
            notes.push_back(
                {.label = notes.empty() ? text_tools::kNoteLocked : "", .text = text_tools::kNoteBuyInShop});
        } else if (level.points_price > 0 && level.levels_first.empty()) {
            notes.push_back({.label = notes.empty() ? text_tools::kNoteLocked : "",
                             .text = std::to_string(level.points_price) + " " + text_tools::kNoteProPointsNext});
        }
        // (a label-less line goes on under the one above: its label is the first's)
        for (mirror::Note& note : notes) {
            if (note.label.empty()) {
                note.label = " ";
            }
        }
    }
    const GoalCount goals = level_goal_count(career, level);
    if (level.am_goals_total >= 0) {
        notes.push_back({.label = text_tools::kNoteGoals, .text = count_of(goals.won, goals.total)});
    } else if (goals.total > 0) {
        notes.push_back({.label = text_tools::kNoteGoals,
                         .text = std::to_string(goals.won) + " " + text_tools::kNoteOf + " " +
                                 std::to_string(goals.total),
                         .done = goals.won == goals.total});
    }
    if (level.competition) {
        static constexpr std::array<const char*, 4> kMedals = {text_tools::kNoteNone, text_tools::kNoteGold,
                                                               text_tools::kNoteSilver, text_tools::kNoteBronze};
        notes.push_back({.label = text_tools::kNoteMedal,
                         .text = core::at(kMedals, static_cast<size_t>(std::clamp(level.medal, 0, 3))),
                         .done = level.medal > 0});
    }
    if (level.stat_points_total > 0) {
        notes.push_back({.label = text_tools::kNoteStatPoints,
                         .text = std::to_string(level.stat_points_got) + " " + text_tools::kNoteOf + " " +
                                 std::to_string(level.stat_points_total),
                         .done = level.stat_points_got == level.stat_points_total});
    }
    if (level.deck_known) {
        notes.push_back({.label = text_tools::kNoteDeck,
                         .text = level.deck_got ? text_tools::kNoteYes : text_tools::kNoteNo,
                         .done = level.deck_got});
    }
    if (level.cash_icons_total > 0) {
        notes.push_back({.label = text_tools::kNoteCashIcons,
                         .text = count_of(level.cash_icons_got, level.cash_icons_total),
                         .done = level.cash_icons_got == level.cash_icons_total});
    }
    if (career.has_cash || level.gaps_total > 0) {
        // (THPS4's game progress: "0/??" for a level never visited)
        notes.push_back({.label = text_tools::kNoteGaps,
                         .text = level.gaps_total > 0 ? count_of(level.gaps_found, level.gaps_total) : "0/??",
                         .done = level.gaps_total > 0 && level.gaps_found == level.gaps_total});
    }
    if (level.records.any) {
        notes.push_back({.label = text_tools::kNoteRecords});
        notes.push_back({.label = text_tools::kNoteHighScore, .text = std::to_string(level.records.high_score)});
        notes.push_back({.label = text_tools::kNoteBestCombo, .text = std::to_string(level.records.best_combo)});
        // (round CAREERFIX) THPS3's "Longest combo %3.2f secs": its record is the most tricks in a combo, shown as
        // hundredths of a second - as THPS3 showed it
        notes.push_back({.label = text_tools::kNoteLongestCombo, .text = secs(level.records.longest_combo)});
        notes.push_back({.label = text_tools::kNoteLongestGrind, .text = secs(level.records.longest_grind)});
        notes.push_back({.label = text_tools::kNoteLongestManual, .text = secs(level.records.longest_manual)});
        notes.push_back({.label = text_tools::kNoteLongestLip, .text = secs(level.records.longest_lip)});
    }
    return notes;
}

// The career's own notes: the skater's pro challenge as THPS4's level select said it, the goal tiers' state.
std::vector<mirror::Note> career_notes_of(const ported_career::CareerProgress& career)
{
    std::vector<mirror::Note> notes;
    if (career.pro_challenge.has || !career.tiers.empty()) {
        notes.push_back({.label = text_tools::kNoteCareer});
    }
    const ported_career::ProChallenge& pro = career.pro_challenge;
    if (pro.has) {
        mirror::Note line{.label = text_tools::kNoteProChallenge};
        if (pro.done) {
            line.text = pro.pro + text_tools::kNoteProChallengeOf;
            line.done = true;
            line.struck = true;
        } else if (pro.open) {
            line.text = pro.where.empty() ? std::string(text_tools::kNoteOpen) : pro.where;
            line.done = true;
        } else {
            line.text = std::to_string(pro.points_to_go) + " " + text_tools::kNoteProPointsToUnlock;
        }
        notes.push_back(std::move(line));
    }
    if (!career.tiers.empty()) {
        notes.push_back({.label = text_tools::kNoteStatus,
                         .text = career.pro ? text_tools::kNotePro : text_tools::kNoteAmateur,
                         .done = career.pro});
        for (const ported_career::TierProgress& tier : career.tiers) {
            notes.push_back({.label = tier.title,
                             .text = tier.open ? text_tools::kNoteOpen : text_tools::kGoalLocked,
                             .done = tier.open});
        }
    }
    return notes;
}

// (round CAREERUI) The roster's skaters' progress as notes - THPS4's game progress' pro challenges ("Complete" / "Not
// Finished", the secret skaters left out) or THPS3's (goals and medals).
std::vector<mirror::Note> skaters_notes(const ported_career::CareerProgress& career)
{
    std::vector<mirror::Note> notes;
    for (const ported_career::SkaterProgress& one : career.skaters) {
        if (one.secret) {
            continue;
        }
        if (one.own_goal >= 0) {
            notes.push_back({.label = one.display,
                             .text = one.own_goal == 1 ? text_tools::kNoteComplete : text_tools::kNoteNotFinished,
                             .done = one.own_goal == 1});
        }
    }
    return notes;
}

// The overlay's newfe_ported_career_menu (vmenu newfe_ported_career_vmenu) and (round CAREERUI) its GAME PROGRESS
// (newfe_ported_progress_vmenu): one item per level, in the order the list shows them - the levels that can be played or
// still lie ahead in the career's order, then the closed ones bought with cash. Drawn as the goals screen's list with its
// selection: each level its goals won / listed, or - closed - the lock and its cost; the career's totals (pro pts, cash)
// on the right, over the skater it is played with and what the source game's level screens said of the selected level
// (level_notes) and of the career (career_notes_of). The items keep the keys (play, unlock, buy); a level's data is the
// career's (ported_career::read_progress), found by its title, the item's words. (round T3CAS4) In the front end its
// game's own career menu rows follow (Change Appearance, Edit Tricks... - the overlay's ported_career_menu_rows): no
// level's state. GAME PROGRESS' rows choose nothing; its last, PRO CHALLENGES (a career whose goal tier is each
// skater's own), lists every pro's.
// (round CASSETTE) A career's level select of 3D models (the engine's game/skate/front_end_models.h, while its models
// are up and its screen takes the pad): the selected level as THPS3's cassette menu's panel showed it in career mode
// (THPS3.exe 0x00445480) - its stat points and deck; a competition's best medal, else its goals won of its goals; a
// locked level's "Level is locked !!!" and what it still needs (its goals' count before its medals', as THPS3 wrote
// the goals' over the medals' - in THPS3's words).
mirror::View level_models_view(const void* screen)
{
    mirror::View view;
    view.kind = mirror::Kind::kLevelModels;
    view.key = screen;
    mirror::ModelsPanel& panel = view.models_;
    panel.level = ported_career::front_end_models::selected_title();
    panel.look = ported_career::front_end_models::panel_look();
    for (std::string* font : {&panel.look.heading.font, &panel.look.line.font}) {
        if (!font->empty()) {
            *font = data_overlay::get_folder() + "\\" + *font; // (the overlay's file, as the skin's fonts)
        }
    }
    view.title = panel.level;
    const std::optional<ported_career::CareerProgress> career = ported_career::read_progress();
    if (!career) {
        return view;
    }
    for (const ported_career::LevelProgress& level : career->levels) {
        if (level.title != panel.level) {
            continue;
        }
        panel.stat_points = level.stat_points_got;
        panel.stat_points_total = level.stat_points_total;
        panel.deck_got = level.deck_got;
        panel.competition = level.competition;
        panel.medal = level.medal;
        const GoalCount goals = level_goal_count(*career, level);
        panel.goals_won = goals.won;
        panel.goals_total = goals.total;
        panel.open = level.open;
        // (round CASSETTE2, port decision D-95c) THPS3's own words (0x00445480): the medals' line - "1 medal needed" when
        // the rule asks for one in all, "1 more medal needed" for the last of more, "%d more medals needed" - then
        // the goals' over it - "1 more goal needed" / "%d more goals needed"
        if (level.goals_needed > 0) {
            panel.needed = level.goals_needed < 2 ? std::string("1 more goal needed")
                                                  : std::to_string(level.goals_needed) + " more goals needed";
        } else if (level.medals_needed > 0) {
            panel.needed = level.medals_needed >= 2 ? std::to_string(level.medals_needed) + " more medals needed"
                           : level.medals_rule == 1 ? std::string("1 medal needed")
                                                    : std::string("1 more medal needed");
        }
        break;
    }
    return view;
}

mirror::View career_list_view(const mirror::MenuRead& read, const mirror::View& list, bool progress_screen)
{
    // (read every frame: the career's figures are its own state, read as it is - what its level scripts decide is made
    // again only when their inputs change, in ported_career::read_progress)
    const std::optional<ported_career::CareerProgress> progress = ported_career::read_progress();
    if (!progress) {
        return list;
    }
    const ported_career::CareerProgress& career = *progress;
    mirror::GoalsRead out;
    out.level = career.title;
    out.in_level = read.in_level_;
    out.progress = true;
    out.career = !progress_screen;
    out.skater = career.skater;
    out.notes = career_notes_of(career);
    if (progress_screen) {
        // (THPS4's game progress: TOTAL GOALS - its goal points -, TOTAL CASH - all it earned)
        if (career.per_goal > 0) {
            out.figures.emplace_back(text_tools::kNoteTotalGoals, std::to_string(career.total_goal_points));
        }
        if (career.has_cash) {
            out.figures.emplace_back(text_tools::kNoteTotalCash, "$" + std::to_string(career.cash_earned));
        }
    } else {
        if (career.per_goal > 0) {
            out.figures.emplace_back(text_tools::kCareerProPts, std::to_string(career.goal_points));
        }
        if (career.has_cash) {
            out.figures.emplace_back(text_tools::kCareerCash, "$" + std::to_string(career.cash));
        }
    }
    if (career.own_stats && career.stat_points_left > 0) {
        out.figures.emplace_back(text_tools::kCareerStatPts, std::to_string(career.stat_points_left));
    }
    // (a list of none of this career's levels is another career's menu, still up for a frame after the switch: drawn
    // with this career's title and figures it showed THPS4's levels as "THPS3 CAREER" - round C4POLISH)
    const bool ours = std::ranges::any_of(list.rows, [&career](const mirror::Row& row) {
        return std::ranges::any_of(career.levels, [&row](const ported_career::LevelProgress& level) {
            return upper_ascii(level.title) == upper_ascii(row.label);
        });
    });
    if (!list.rows.empty() && !ours) {
        return list;
    }
    bool cash_group = false;
    // (round T3CAS5: a word-less item that can't be chosen - the career menu's divider, its source game's "-------" -
    // isn't a row of the list's view, which leaves decorations out: it comes back from the menu's items as a heading
    // with no words, its rule drawn where it stands)
    int next_item = 0;
    bool actions = false; // (round CAREERUI2: past the first of its game's career menu rows - their lane)
    const auto dividers_before = [&read, &next_item, &out, &actions](int item) {
        for (; next_item < item && std::cmp_less(next_item, read.items.size()); ++next_item) {
            const mirror::ItemRead& it = core::at(read.items, static_cast<size_t>(next_item));
            const bool wordless = std::ranges::all_of(it.texts, [](const std::string& t) { return t.empty(); });
            if (!it.focusable && wordless) {
                out.goals.push_back({.text = "", .mark = mirror::GoalMark::kNone, .reward = 0, .index = -1,
                                     .focusable = false, .heading = true, .action = actions});
            }
        }
        next_item = std::max(next_item, item + 1);
    };
    for (const mirror::Row& row : list.rows) {
        if (row.index >= 0) {
            dividers_before(row.index);
        }
        const ported_career::LevelProgress* level = nullptr;
        for (const ported_career::LevelProgress& candidate : career.levels) {
            if (upper_ascii(candidate.title) == upper_ascii(row.label)) {
                level = &candidate;
            }
        }
        mirror::GoalRead goal{.text = row.label, .mark = mirror::GoalMark::kOpen, .reward = 0, .index = row.index,
                              .focusable = row.focusable};
        if (level) {
            const GoalCount goals = level_goal_count(career, *level);
            out.won += goals.won;
            out.total += goals.total;
            goal.notes = level_notes(career, *level);
            if (!level->open) {
                goal.mark = mirror::GoalMark::kLocked;
                if (level->cash_price > 0 && !level->in_shop) {
                    goal.cost = "$" + std::to_string(level->cash_price);
                    goal.cost_is_cash = true;
                    if (!cash_group) {
                        cash_group = true;
                        out.goals.push_back({.text = text_tools::kCareerCashGroup, .mark = mirror::GoalMark::kNone,
                                             .reward = 0, .index = -1, .focusable = false, .heading = true});
                    }
                } else if (level->points_price > 0) {
                    goal.cost = std::to_string(level->points_price) + " " + text_tools::kCareerCostPoints;
                }
                // (the overlay makes a closed level a row to highlight; only one that can be bought now is chosen)
                goal.chooses = (goal.cost_is_cash && career.cash >= level->cash_price) ||
                               (!goal.cost_is_cash && level->points_price > 0 &&
                                career.goal_points >= level->points_price);
            } else {
                goal.value = count_of(goals.won, goals.total);
                if (goals.total > 0 && goals.won == goals.total) {
                    goal.mark = mirror::GoalMark::kWon;
                }
            }
        } else if (progress_screen && row.focusable) {
            // (GAME PROGRESS' PRO CHALLENGES: every pro's own challenge on the right)
            goal.mark = mirror::GoalMark::kNone;
            goal.notes = skaters_notes(career);
            int complete = 0;
            int listed = 0;
            for (const ported_career::SkaterProgress& one : career.skaters) {
                if (!one.secret && one.own_goal >= 0) {
                    ++listed;
                    complete += one.own_goal == 1 ? 1 : 0;
                }
            }
            goal.value = count_of(complete, listed);
        } else {
            // (round T3CAS4: a row of its game's own career menu after the levels - Change Appearance, Edit Tricks...
            // - no level's state; its divider, a word-less row, a gap)
            goal.mark = mirror::GoalMark::kNone;
            goal.heading = !row.focusable && row.label.empty();
            goal.action = !progress_screen;
            actions = goal.action;
        }
        if (std::cmp_equal(list.selected, &row - list.rows.data())) {
            out.selected = static_cast<int>(out.goals.size());
        }
        out.goals.push_back(std::move(goal));
    }
    // (round T4MINI2) The career's count is the engine's one count (ported_career progress_of, as the skater select's and
    // PortedCareer_GetGoalTotal): with one career for all skaters every goal of every level, each pro's own challenge
    // among them (THPS4's TOTAL GOALS n / 190); a level's row stays the level's own count (level_goal_count: THPS4's
    // level_select_menu_add_item - num_beaten of num_am_goals, of num_goals once GoalManager_IsPro).
    for (const ported_career::SkaterProgress& one : career.skaters) {
        if (one.current) {
            out.won = one.goals_won;
            out.total = one.goals_total;
        }
    }
    mirror::View view = mirror::get_goals(out);
    view.key = list.key;
    if (progress_screen) {
        view.goals_career_ = false; // (no keys of its own: its rows choose nothing)
    }
    log_goals(progress_screen ? "career progress" : "career list", view);
    return view;
}

// --- (round CAREERUI) a ported career's shop: THPS4's secrets shop ---

// The overlay's ported_career_shop (newfe_ported_shop_vmenu: the shop's lists, then Done) and ported_career_shop_list
// (newfe_ported_shop_list_vmenu: a list's items, in order - bought ones and an empty list's line not focusable). Drawn as
// the goals screen: each item with its price in the cost column (a closed row: the key buys), DONE once bought; the
// highlighted one's description on the right; the cash in hand as the career's figure. The items keep the keys (the
// overlay's dialogs: "Buy this item?", "You don't have enough Cash!").
mirror::View shop_view(const mirror::MenuRead& read, const mirror::View& list, bool items)
{
    const std::optional<ported_career::CareerShop> shop = ported_career::read_shop();
    if (!shop) {
        return list;
    }
    mirror::GoalsRead out;
    out.level = shop->title;
    out.in_level = read.in_level_;
    out.career = true;
    out.kicker = text_tools::kShopKicker;
    out.select_hint = true;
    out.figures.emplace_back(text_tools::kCareerCash, "$" + std::to_string(shop->cash));
    // (the list shown: the one whose items are the rows, by name in order)
    const ported_career::ShopList* shown = nullptr;
    if (items) {
        for (const ported_career::ShopList& one : shop->lists) {
            const bool same = one.items.size() == list.rows.size() &&
                              std::ranges::equal(one.items, list.rows, [](const auto& item, const mirror::Row& row) {
                                  return upper_ascii(item.name) == upper_ascii(row.label);
                              });
            if (same) {
                shown = &one;
            }
        }
        if (shown == nullptr) {
            return list;
        }
        out.level = shown->title;
    }
    for (size_t i = 0; i < list.rows.size(); ++i) {
        const mirror::Row& row = core::at(list.rows, i);
        mirror::GoalRead goal{.text = row.label, .mark = mirror::GoalMark::kNone, .reward = 0, .index = row.index,
                              .focusable = row.focusable};
        if (shown != nullptr) {
            const ported_career::ShopItem& item = core::at(shown->items, i);
            if (item.bought) {
                goal.mark = mirror::GoalMark::kWon;
            } else if (item.for_sale) {
                goal.mark = mirror::GoalMark::kLocked;
                goal.cost = "$" + std::to_string(item.price);
                goal.cost_is_cash = true;
            }
            if (!item.description.empty()) {
                goal.notes.push_back({.label = "", .text = item.description, .wide = true});
            }
            if (item.price > 0) {
                goal.notes.push_back({.label = text_tools::kNotePrice, .text = "$" + std::to_string(item.price),
                                      .done = item.bought, .struck = item.bought});
            }
        } else {
            // (a list of the shop: how many of its items are bought)
            for (const ported_career::ShopList& one : shop->lists) {
                if (upper_ascii(one.title) == upper_ascii(row.label)) {
                    const auto bought = std::ranges::count_if(one.items, [](const auto& it) { return it.bought; });
                    const auto sold = std::ranges::count_if(
                        one.items, [](const auto& it) { return it.bought || it.for_sale || it.price > 0; });
                    if (sold > 0) {
                        goal.value = count_of(static_cast<int>(bought), static_cast<int>(sold));
                    }
                }
            }
        }
        if (std::cmp_equal(list.selected, i)) {
            out.selected = static_cast<int>(out.goals.size());
        }
        out.goals.push_back(std::move(goal));
    }
    mirror::View view = mirror::get_goals(out);
    view.key = list.key;
    log_goals(items ? "career shop list" : "career shop", view);
    return view;
}

// --- (round T1STORY) a story career's difficulty menu ---

// The overlay's newfe_ported_career_difficulty_menu (newfe_ported_difficulty_vmenu: the career's difficulty rows, in
// order - THUG1's skateshop.qb create_career_difficulty_menu): drawn as the goals screen, the highlighted row's
// description on the right (THUG1's diff_desc_box under its menu).
mirror::View difficulty_view(const mirror::MenuRead& read, const mirror::View& list)
{
    const std::vector<ported_career::story::DifficultyRow> rows = ported_career::story::difficulty_rows();
    if (rows.size() != list.rows.size()) {
        return list;
    }
    mirror::GoalsRead out;
    out.level = text_tools::kDifficultyTitle;
    out.in_level = read.in_level_;
    out.career = true;
    out.kicker = text_tools::kDifficultyKicker;
    out.select_hint = true;
    for (size_t i = 0; i < list.rows.size(); ++i) {
        const mirror::Row& row = core::at(list.rows, i);
        mirror::GoalRead goal{.text = row.label, .mark = mirror::GoalMark::kNone, .reward = 0, .index = row.index,
                              .focusable = row.focusable};
        if (!core::at(rows, i).description.empty()) {
            goal.notes.push_back({.label = "", .text = core::at(rows, i).description, .wide = true});
        }
        if (std::cmp_equal(list.selected, i)) {
            out.selected = static_cast<int>(out.goals.size());
        }
        out.goals.push_back(std::move(goal));
    }
    mirror::View view = mirror::get_goals(out);
    view.key = list.key;
    log_goals("story difficulty", view);
    return view;
}

// A story career's chapter menu (THUG1's chapter_menu.qb build_chapter_goal_list_menu: chap_vmenu, a row for each goal
// of the chapter shown, stage by stage - its own scripts keep the pad: Left / Right another chapter, a goal chosen
// started). Drawn as the goals screen with all THUG1's menu showed: "Chapter N: <level>", the chapter's title and
// description, each goal won or not and its stage, the goals still needed to go on (THUG1's
// calculate_chapter_goals_to_continue), the chapter's status.
mirror::View story_chapter_view(const mirror::MenuRead& read, const mirror::View& list)
{
    const std::optional<ported_career::story::ChapterRead> chapter = ported_career::story::read_menu_chapter();
    if (!chapter) {
        return list;
    }
    std::vector<std::pair<int, const ported_career::story::ChapterGoal*>> goals; // (stage, goal)
    for (size_t st = 0; st < chapter->stages.size(); ++st) {
        for (const auto& goal : core::at(chapter->stages, st).goals) {
            goals.emplace_back(static_cast<int>(st), &goal);
        }
    }
    if (goals.size() != list.rows.size()) {
        return list;
    }
    mirror::GoalsRead out;
    out.level = "Chapter " + std::to_string(chapter->index + 1) + ": " + chapter->level_title;
    out.in_level = read.in_level_;
    out.career = true;
    out.kicker = chapter->title;
    out.select_hint = true;
    if (!chapter->description.empty()) {
        out.notes.push_back({.label = "", .text = chapter->description, .wide = true});
    }
    const char* status = chapter->status >= 2   ? text_tools::kChapterStatusDone
                         : chapter->status == 1 ? text_tools::kChapterStatusOpen
                                                : text_tools::kChapterStatusLocked;
    out.figures.emplace_back(text_tools::kChapterKicker, status);
    if (chapter->current) {
        out.figures.emplace_back(text_tools::kChapterStage, std::to_string(chapter->current_stage + 1));
        out.figures.emplace_back(text_tools::kChapterToContinue, std::to_string(chapter->to_continue));
    }
    for (size_t i = 0; i < list.rows.size(); ++i) {
        const mirror::Row& row = core::at(list.rows, i);
        const auto& [stage, goal] = core::at(goals, i);
        mirror::GoalRead line{.text = row.label, .mark = goal->won ? mirror::GoalMark::kWon : mirror::GoalMark::kOpen,
                              .reward = 0, .index = row.index, .focusable = row.focusable};
        line.notes.push_back({.label = text_tools::kChapterStage, .text = std::to_string(stage + 1)});
        if (std::cmp_equal(list.selected, i)) {
            out.selected = static_cast<int>(out.goals.size());
        }
        out.goals.push_back(std::move(line));
    }
    mirror::View view = mirror::get_goals(out);
    view.key = list.key;
    log_goals("story chapter", view);
    return view;
}

// --- a competition's screens (round C3COMP) ---

// A competition's heat results (goal_comp_show_run_scores / goal_comp_add_leader_board: comp_root_anchor, after
// EndCompetitionRun) and a ported career's final results (ported_career_comp_results: comp_final_anchor), while a
// competition goal is active. Read from the game's competition, not from the original's elements; their speech box
// keeps the pad (X: goal_comp_continue / ported_career_comp_results_done).
bool competition_up()
{
    return (game_screens::get_find(name_hash("comp_root_anchor")) != nullptr ||
            game_screens::get_find(name_hash("comp_final_anchor")) != nullptr) &&
           goals::view::read_competition().has_value();
}

mirror::View competition_view()
{
    constexpr int kHeats = 3;
    const goals::view::CompetitionState state = goals::view::read_competition().value_or(goals::view::CompetitionState{});
    mirror::CompetitionRead read;
    read.level = goals::view::level_name();
    read.final = game_screens::get_find(name_hash("comp_final_anchor")) != nullptr;
    read.heat = std::clamp(state.run, 1, kHeats);
    read.judges = state.judges;
    read.points = state.points;
    for (const goals::view::CompetitionStanding& standing : state.standings) {
        read.standings.push_back({.name = standing.name, .points = standing.points, .player = standing.player});
    }
    read.place = state.place;
    mirror::View view = mirror::get_competition(read);
    static int s_logged_heat = 0;
    static bool s_logged_final = false;
    if (s_logged_heat != read.heat || s_logged_final != read.final) {
        s_logged_heat = read.heat;
        s_logged_final = read.final;
        get_log("new front end: restyled - the competition \"%s\", %s heat %d, run score %d, place %d", view.title.c_str(),
                read.final ? "final results after" : "results of", read.heat, read.points, read.place);
    }
    return view;
}

// --- a ported career's end-of-run statistics and level records (round T3CEND2) ---

// THPS3's statistics_screen / Records_screen in its career (the pipeline's career_pause.ts: ported_statistics_anchor /
// ported_records_anchor up with the CONTINUE dialog that holds the game flow): the dialog drawn as the screen, its words
// read from the career's records (ported_career::run_records - the source's texts), not from the elements.
bool records_screen_up()
{
    return game_screens::get_find(name_hash("ported_statistics_anchor")) != nullptr ||
           game_screens::get_find(name_hash("ported_records_anchor")) != nullptr;
}

mirror::View records_view(const mirror::View& dialog)
{
    const std::optional<ported_career::RunRecords> records = ported_career::run_records();
    if (!records) {
        return dialog;
    }
    mirror::View view = dialog;
    view.kind = mirror::Kind::kRecords;
    view.over_game_ = true;
    mirror::RecordsPanel& panel = view.records_;
    panel.level_records = game_screens::get_find(name_hash("ported_records_anchor")) != nullptr;
    panel.level = goals::view::level_name();
    const auto rows = [](const std::vector<ported_career::RecordLine>& lines) {
        std::vector<mirror::RecordRow> out;
        for (const ported_career::RecordLine& line : lines) {
            out.push_back({.label = line.label, .initials = line.initials, .value = line.value, .fresh = line.fresh});
        }
        return out;
    };
    panel.statistics = rows(records->statistics);
    panel.best_combo_tricks = records->best_combo_tricks;
    panel.high_scores = rows(records->high_scores);
    panel.best_combos = rows(records->best_combos);
    panel.longest = rows(records->longest);
    static int s_logged = -1;
    if (s_logged != (panel.level_records ? 1 : 0)) {
        s_logged = panel.level_records ? 1 : 0;
        get_log("new front end: restyled - the career's %s (%zu tricks in the best combo)",
                panel.level_records ? "level records" : "run statistics", panel.best_combo_tricks.size());
    }
    return view;
}

// What to restyle now (kind None: nothing).
mirror::View mirror_now()
{
    static mirror::Policy policy;
    static int g_policy_frames = 0;
    if (g_policy_frames-- <= 0) { // (the ini read twice a second)
        policy = mirror_policy();
        g_policy_frames = kPolicyFrames;
        mirror::set_button_namer(pad_button_label_for);
    }
    // (online too - tested by the user by hand, never by a tool)
    if ((current_load_state() == 0U) || loading_screen_up() || (ext::game_owner() != nullptr)) {
        return {};
    }
    // (the game's level select - a network game's or any other: ours, never restyled as a list)
    if (level_select_screen_up() && (net_level_select_up() || !new_frontend_state().game_levels_.sections().empty())) {
        return {};
    }
    // (classic mode's goals screen - the end of a run, VIEW GOALS: no menu takes the pad there - its key hint's menu
    // would be taken for one)
    if (classic_goals_up() && !dialog_up()) {
        return classic_goals_view();
    }
    if (competition_up() && !dialog_up()) {
        return competition_view();
    }
    bool in_dialog = false;
    UiWidget* menu = active_menu(&in_dialog);
    // (none takes the pad yet, paused, in the front end or with a menu's anchor up: the menu being made - restyled from
    // its first frame, never drawn as the game makes it while it animates in; one that still doesn't take the pad after
    // half a second belongs to a screen worked some other way - restyled all the same (round NEWUI), logged. The anchors
    // - current_menu_anchor, dialog_box_anchor, the game's own "a menu is up" (FrontEnd::tick_frame) - cover the menus
    // made while the game runs on: a network game's pause menu (handle_start_pressed doesn't pause in a network game)
    // and the screens it opens, which were drawn as the game made them until they took the pad - the user's report of
    // 2026-11-02, the original pause menu for the first frames)
    static const UiWidget* s_coming = nullptr;
    static int s_coming_frames = 0;
    constexpr int kComingAtMost = 30;
    if (!menu && (get_paused() || in_front_end() || game_screens::get_find(name_hash("current_menu_anchor")) ||
                  game_screens::get_find(name_hash("dialog_box_anchor")))) {
        UiWidget* coming = active_menu(&in_dialog, true);
        s_coming_frames = coming && coming == s_coming ? s_coming_frames + 1 : 1;
        s_coming = coming;
        menu = coming;
        if (coming && s_coming_frames == kComingAtMost + 1) {
            get_log("new front end: the original's menu %08X is shown without taking the pad - restyled all the same",
                    id_of_element(coming));
        }
    } else {
        s_coming = nullptr;
    }
    if (!in_dialog && stats_screen_up(menu)) {
        // (the stats screen - its menus, or the story's stat being changed with none of them taking the pad)
        const mirror::View stats = mirror::get_build(read_stats(menu), policy);
        if (menu_mirror().mirror_logged_ != "stats") {
            menu_mirror().mirror_logged_ = "stats";
            get_log("new front end: restyled - the stats screen \"%s\", %zu stats", stats.title.c_str(), stats.rows.size());
        }
        return stats;
    }
    if (!menu) {
        // A screen with no menu (round NEWUI; round FEFIX): paused or in the front end, a focused element worked by its
        // own pad handlers - THPS4's pro challenge intro, the controller-unplugged notice: drawn as a message panel
        // (Kind::Message: its heading, its words, its key hint bar's prompt); its own handlers still get the keys and
        // buttons.
        // (round CASSETTE: or a career's level select of 3D models - up in its front-end level, a level played)
        UiWidget* screen = (get_paused() || in_front_end() || ported_career::front_end_models::shown()) ? focused_screen()
                                                                                                     : nullptr;
        static const UiWidget* s_screen = nullptr;
        static int s_screen_frames = 0;
        s_screen_frames = screen && screen == s_screen ? s_screen_frames + 1 : 1;
        s_screen = screen;
        if (!screen) {
            return {};
        }
        if (s_screen_frames <= mirror::kFramesUnsettled) {
            mirror::View settling; // (hidden while it settles: it may be a screen on its way out)
            settling.unsettled = true;
            return settling;
        }
        if (ported_career::front_end_models::shown()) {
            mirror::View models = level_models_view(screen);
            if (menu_mirror().mirror_logged_ != "level models") {
                menu_mirror().mirror_logged_ = "level models";
                get_log("new front end: restyled - a career's level select of 3D models, \"%s\" selected",
                        models.title.c_str());
            }
            return models;
        }
        mirror::View view = mirror::get_message(read_screen(screen));
        std::array<char, kDecisionKeySize> key{};
        text::format_to(key, "%08X screen", id_of_element(screen));
        if (menu_mirror().mirror_logged_ != key.data()) {
            menu_mirror().mirror_logged_ = key.data();
            const char* name = script::look_up_hash_name(id_of_element(screen));
            get_log("new front end: restyled - a message panel %08X%s%s%s \"%s\", %zu paragraphs, hints \"%s\"",
                    id_of_element(screen), name ? " (" : "", name ? name : "", name ? ")" : "", view.title.c_str(),
                    view.lines.size(), view.hints.empty() ? "" : view.hints.front().c_str());
        }
        return view;
    }
    // A create mode's editor chosen on the restyled CREATE-A-MODES (its item selected when that menu went): its menus
    // are left as they are - until the main menu or CREATE-A-MODES is back.
    static uint32_t s_last_menu = 0;
    static uint32_t s_last_item = 0;
    static const char* const kEditor = "a create mode's editor";
    const uint32_t menu_id = id_of_element(menu);
    const bool create_modes = game_screens::get_find(name_hash("menu_cas")) != nullptr;
    if (menu_mirror().left_original_ == kEditor && (menu_id == name_hash("main_vmenu") || create_modes)) {
        menu_mirror().left_original_ = nullptr;
    }
    if (!menu_mirror().left_original_ && menu_id != s_last_menu && s_last_menu == name_hash("main_menu") && !create_modes &&
        menu_id != name_hash("main_vmenu")) { // (Back to the main menu isn't an editor)
        for (const char* editor : {"menu_cas", "menu_cat", "menu_creategoals", "menu_parked", "menu_cagr"}) {
            if (s_last_item == name_hash(editor)) {
                get_log("new front end: %s - its menus restyled lighter over its view", editor);
                menu_mirror().left_original_ = kEditor;
            }
        }
    }
    s_last_menu = menu_id;
    {
        const int selected = menu_reading::selected_index(menu);
        const UiWidget* item = first_child(menu);
        for (int i = 0; item && i < selected; ++i) {
            item = get_next(item);
        }
        s_last_item = item && selected >= 0 ? id_of_element(item) : 0;
    }
    mirror::Policy now = policy;
    now.editor = now.editor || menu_mirror().left_original_ != nullptr;
    const UiWidget* keyboard = in_dialog ? nullptr : keyboard_of(menu);
    const mirror::MenuRead read = keyboard ? read_keyboard(menu) : read_menu(menu, in_dialog);
    mirror::View view = mirror::get_build(read, now);
    if (menu_id == name_hash("view_goals_vmenu") && view.kind == mirror::Kind::kLinkChain) {
        return story_goals_view(read, view);
    }
    if (menu_id == name_hash("newfe_ported_career_vmenu") && view.kind == mirror::Kind::kLinkChain) {
        return career_list_view(read, view, false);
    }
    if (menu_id == name_hash("newfe_ported_progress_vmenu") && view.kind == mirror::Kind::kLinkChain) {
        return career_list_view(read, view, true);
    }
    if (menu_id == name_hash("newfe_ported_shop_vmenu") && view.kind == mirror::Kind::kLinkChain) {
        return shop_view(read, view, false);
    }
    if (menu_id == name_hash("newfe_ported_shop_list_vmenu") && view.kind == mirror::Kind::kLinkChain) {
        return shop_view(read, view, true);
    }
    if (menu_id == name_hash("newfe_ported_difficulty_vmenu") && view.kind == mirror::Kind::kLinkChain) {
        return difficulty_view(read, view);
    }
    if (menu_id == name_hash("chap_vmenu") && ported_career::story::active()) {
        return story_chapter_view(read, view);
    }
    if (view.kind == mirror::Kind::kDialog && records_screen_up()) {
        return records_view(view);
    }
    // The guard (round NEWUI): the original's look is never shown. A menu with nothing to show yet stays hidden a few
    // frames (the original may still be building it); one still so after them - a screen the new front end doesn't know
    // - is an error in the log, naming it, and is drawn with the generic menu.
    static const UiWidget* s_unsettled_menu = nullptr;
    static int s_unsettled_frames = 0;
    bool guarded = false;
    if (view.kind == mirror::Kind::kNone) {
        s_unsettled_frames = menu == s_unsettled_menu ? s_unsettled_frames + 1 : 1;
        s_unsettled_menu = menu;
        if (!view.unsettled || s_unsettled_frames > mirror::kFramesUnsettled) {
            const std::string why = view.why;
            view = mirror::get_generic(read, now);
            view.why = why;
            guarded = true;
        }
    } else {
        s_unsettled_menu = nullptr;
    }
    // (each menu's decision logged once)
    std::array<char, kDecisionKeySize> key{};
    text::format_to(key, "%08X %s %s %d", id_of_element(menu), mirror::kind_name(view.kind), view.why.c_str(),
                    guarded ? 1 : 0);
    if (menu_mirror().mirror_logged_ != key.data()) {
        menu_mirror().mirror_logged_ = key.data();
        if (guarded) {
            const char* name = script::look_up_hash_name(id_of_element(menu));
            get_log("new front end: ERROR - an original screen the new front end doesn't know: menu %08X%s%s%s \"%s\" (%s) - "
                    "drawn with the generic menu, %zu rows",
                    id_of_element(menu), name ? " (" : "", name ? name : "", name ? ")" : "", view.title.c_str(),
                    view.why.empty() ? "not recognised" : view.why.c_str(), view.rows.size());
            dump_left_menu(menu, view.why);
        } else if (view.kind != mirror::Kind::kNone) {
            get_log("new front end: restyled - the original's %s (%08X) \"%s\", %zu rows", mirror::kind_name(view.kind),
                    id_of_element(menu), view.title.c_str(), view.rows.size());
            // (each row's value as first shown - a key binding's trick, a setting's state)
            for (size_t i = 0; i < view.rows.size(); ++i) {
                const mirror::Row& row = core::at(view.rows, i);
                if (!row.value.empty()) {
                    get_log("new front end:   %02zu %s: %s", i + 1, row.label.c_str(), row.value.c_str());
                }
            }
        }
    }
    return view;
}

// NOT ORIGINAL grouping - the cover over the game's screen, the dialog under it, and the front end's settling and
// waiting (were globals). Made on first use, never destroyed (screen_cover()).
struct ScreenCover {
    // The cover over a hand-off's end (Cover in new_frontend_model.h): what it draws meanwhile - ours (menu_state() as it was)
    // or the restyled screen last up (a copy: the tracker forgets it as it goes).
    Cover cover_{};
    mirror::Tracker cover_tracker_{};
    float cover_scroll_ = 0.0F;
    // A dialog box in the front end (QUIT?, the warnings): the restyled screen it came up over, drawn under it (dimmed by the
    // dialog's own ground) - the front end's 3D scene (the skate shop, the skater standing) is never seen through a dialog
    // (the user's report, 2026-11-02: Quit showed the skate shop).
    mirror::Tracker dialog_under_{};
    bool dialog_under_on_ = false;
    float dialog_under_scroll_ = 0.0F;
    bool mirror_would_restyle_ = false; // (this frame's decision: the menu up is one to restyle)
    // The original's elements held hidden though nothing is restyled yet: frames left while a menu that would be (or is
    // still being built - View::unsettled) went; frames a menu has stayed unsettled (shown as the game made it after
    // kFramesUnsettled).
    int hold_frames_ = 0;
    int unsettled_frames_ = 0;
    // The front end come up (loaded, the loading screen gone) and none of its menus restyled or left original yet: ours
    // draws its ground and the main menu's art meanwhile (Paint::Waiting) - the front end's 3D scene never shows bare.
    bool front_end_was_ = false;
    bool awaiting_front_end_ = false;
    float await_time_ = 0.0F;
};

ScreenCover& screen_cover()
{
    static core::NoDestroy<ScreenCover> state;
    return state.get();
}

constexpr float kAwaitAtMost = 8.0F; // (seconds: then the front end as it is)

void start_cover(Cover::Over over, const char* why)
{
    if (screen_cover().cover_.get_on() && screen_cover().cover_.get_drawn() == over) {
        return;
    }
    get_log("new front end: covering - %s (%s drawn until the next screen is ready)", why,
            over == Cover::Over::kOurs ? "ours" : "the restyled screen");
    screen_cover().cover_.kickoff(over);
    hide_root(true);
}

// Each frame (tick_frame and before_screen_layout): the game's level select asks for ours - a network game's (the
// levels' data, the game's locks) or any other (read from its items: read_game_levels) - once each time it comes up
// (again after the created park's menu over it went); hidden from that frame on.
void watch_net_level_select()
{
    static bool s_was_up = false;
    const bool net = net_level_select_up();
    const bool up = net || level_select_screen_up();
    const bool came_up = up && !s_was_up;
    s_was_up = up;
    if (!up && new_frontend_state().open_screen_ == Screen::kLevels &&
        (new_frontend_state().open_levels_ == LevelsFor::kNet || new_frontend_state().open_levels_ == LevelsFor::kGame)) {
        new_frontend_state().open_screen_ = Screen::kMain; // (it went before ours could come up)
        new_frontend_state().open_back_ = 0;
    }
    if (!up) {
        // (the menu keeps its own copy of the views beside a pointer to the catalogue: a menu still on the game's levels
        // as they go drops its views with them, so no view names a section the emptied catalogue no longer has; ours
        // showing them goes too - the game's select was left under it, not through our Back, which goes first)
        if (menu_state().payload() == &new_frontend_state().game_levels_ && !new_frontend_state().game_views_.empty()) {
            menu_state().set_views({});
            if (new_frontend_state().state_ == State::kShown && menu_state().get_shown() == Screen::kLevels) {
                get_log("new front end: the game's level select went from under ours - ours goes with it");
                change_phase(State::kAway);
            }
        }
        new_frontend_state().game_levels_ = Catalogue{};
        new_frontend_state().game_views_.clear();
        new_frontend_state().game_level_items_.clear();
    }
    if (!came_up || new_frontend_state().state_ == State::kShown || new_frontend_state().state_ == State::kLaunching ||
        new_frontend_state().open_screen_ != Screen::kMain) {
        return;
    }
    if (!net) {
        if (!read_game_levels()) {
            get_log("new front end: ERROR - the game's level select has no levels ours can read - drawn with the generic "
                    "menu");
            return;
        }
        new_frontend_state().open_screen_ = Screen::kLevels;
        new_frontend_state().open_levels_ = LevelsFor::kGame;
        new_frontend_state().open_back_ = 0;
        get_log("new front end: the game's level select (%s, %zu levels) - ours over it",
                game_screens::active_ruleset_label().c_str(), new_frontend_state().game_level_items_.size());
        hide_root(true);
        return;
    }
    const bool server_options = script_integer("in_server_options") == 1;
    new_frontend_state().open_screen_ = Screen::kLevels;
    new_frontend_state().open_levels_ = LevelsFor::kNet;
    new_frontend_state().open_back_ = name_hash(server_options ? "network_level_select_pad_back" : "level_select_menu_exit");
    get_log("new front end: the game's level select for a network game (%s) - ours over it",
            server_options ? "the host options" : "a network game's change of level");
    hide_root(true);
}

// A level chosen on ours over the game's own level select: that level's item chosen - its own pad_choose, as the
// player's press on it (level_select_valid_choice, then the callback the mode gave it: a change of level, the created
// park's menu, a locked one's nothing).
void choose_game_level(modules::FrontEnd* front_end, const std::string& load)
{
    change_phase(State::kAway);
    new_frontend_state().shown_back_ = 0;
    const NewFrontendState& state = new_frontend_state();
    UiWidget* item = nullptr;
    if (!state.game_levels_.sections().empty()) {
        const std::vector<StageMap>& levels = state.game_levels_.sections().front().levels;
        for (size_t i = 0; i < levels.size() && i < state.game_level_items_.size(); ++i) {
            if (core::at(levels, i).load == load) {
                item = game_screens::get_find(core::at(state.game_level_items_, i));
                break;
            }
        }
    }
    if (!item || !level_select_screen_up()) {
        get_log("new front end: %s - the game's level select for it is gone; nothing chosen", load.c_str());
        return;
    }
    get_log("new front end: the game's level select - %s chosen (its own item)", load.c_str());
    game_screens::launch_pad(front_end, modules::FrontEnd::kPadChoose, item);
    start_cover(Cover::Over::kOurs, "a level chosen on the game's level select");
}

// A level chosen on ours over a network game's level select: what that select's item does with it
// (level_select_valid_choice's level_callback_script, given the item's level_info - its level and text). CREATED
// PARK opens the game's own created park menu over the select (Play Park / Load Park / Pre-Made Parks, the player
// count checked there), ours back once it goes.
void choose_net_level(const std::string& load)
{
    const std::optional<LevelPlace> place = new_frontend_state().catalogue_.get_find(load);
    const StageMap* level =
        place ? &core::at(core::at(new_frontend_state().catalogue_.sections(), place->section).levels, place->level)
              : nullptr;
    // NOT ORIGINAL (TP-R14): a player who can't play it joined since the list was made - listed again, locked
    if (const std::string why = online::level_gate::session_refusal(name_hash(load.c_str())); !why.empty()) {
        get_log("new front end: the network game's level %s refused - %s", load.c_str(), why.c_str());
        refresh_level_views();
        return;
    }
    change_phase(State::kAway);
    new_frontend_state().shown_back_ = 0;
    if (!level || !net_level_select_up()) {
        get_log("new front end: %s - the game's level select for it is gone; nothing chosen", load.c_str());
        return;
    }
    if (_stricmp(level->level_num_name_.c_str(), "LevelNum_Sk5ed") == 0) {
        get_log("new front end: the network game's level - the created park: the game's own menu for it");
        start_cover(Cover::Over::kOurs, "the created park's menu");
        script::spawn_script(name_hash("level_select_created_park_menu"), nullptr);
        return;
    }
    const bool server_options = script_integer("in_server_options") == 1;
    const char* script = server_options ? "level_select_menu_exit" : "level_select_change_level";
    get_log("new front end: the network game's level - %s (%s)", load.c_str(), script);
    gsl::owner<script::Struct*> params = script::new_struct();
    params->put_name_key(checksums::Name{name_hash("level")}, name_hash(load.c_str()));
    params->append_word(name_hash("text"), level->name.c_str());
    script::spawn_script(name_hash(script), params);
    params->get_clear();
    script::delete_struct(params);
    start_cover(Cover::Over::kOurs, "a level chosen for the network game");
}

// Once a frame while ours isn't drawn (before_screen_layout): the restyled screen up or down, the original's elements
// hidden under it.
void update_mirror(float dt, bool allowed)
{
    const mirror::View now = allowed ? mirror_now() : mirror::View{};
    screen_cover().mirror_would_restyle_ = now.kind != mirror::Kind::kNone;
    // (a menu that will be restyled, or one still being built: its elements hidden from the frame it is first seen -
    // the tracker brings ours up a frame or so later; meanwhile nothing of the menu is drawn, never the original)
    screen_cover().unsettled_frames_ = now.kind == mirror::Kind::kNone && now.unsettled ? screen_cover().unsettled_frames_ + 1 : 0;
    if (screen_cover().mirror_would_restyle_ ||
        (screen_cover().unsettled_frames_ > 0 && screen_cover().unsettled_frames_ <= mirror::kFramesUnsettled)) {
        screen_cover().hold_frames_ = mirror::kFramesToHide;
    } else if (screen_cover().hold_frames_ > 0) {
        --screen_cover().hold_frames_;
    }
    const bool was_up = menu_mirror().mirror_.get_up();
    mirror::Tracker before;
    if (was_up) {
        before = menu_mirror().mirror_;
    }
    const bool up = menu_mirror().mirror_.tick_frame(now, dt);
    if (up && !was_up) {
        get_log("new front end: restyling the original's %s", mirror::kind_name(menu_mirror().mirror_.get_shown().kind));
        ported_career::resident_front_end::next_screen_up(); // (round RESUMELIVE)
        menu_mirror().mirror_scroll_ = 0.0F;
    }
    if (!up && was_up) {
        get_log("new front end: the restyled screen gone");
        menu_mirror().mirror_hits_.clear();
        // (what comes next - ours, another restyled screen, an original one - may take a few frames: the restyled
        // screen stays drawn meanwhile, never the original under it)
        if (allowed && (current_load_state() != 0U) && !loading_screen_up()) {
            screen_cover().cover_tracker_ = before;
            screen_cover().cover_scroll_ = menu_mirror().mirror_scroll_;
            start_cover(Cover::Over::kRestyled, "the restyled screen went");
        }
    }
    if (up || screen_cover().hold_frames_ > 0) {
        hide_root(true);
    }
    // (the screen under a dialog: the restyled one it replaced; kept while the dialog - or the cover drawing it - is up)
    const bool dialog_now = up && menu_mirror().mirror_.get_shown().kind == mirror::Kind::kDialog;
    if (dialog_now && was_up && before.get_shown().kind != mirror::Kind::kDialog) {
        screen_cover().dialog_under_ = before;
        screen_cover().dialog_under_scroll_ = menu_mirror().mirror_scroll_;
        screen_cover().dialog_under_on_ = true;
    } else if (dialog_now && !was_up && screen_cover().cover_.get_drawn() == Cover::Over::kRestyled &&
               screen_cover().cover_tracker_.get_shown().kind != mirror::Kind::kDialog) {
        screen_cover().dialog_under_ = screen_cover().cover_tracker_;
        screen_cover().dialog_under_scroll_ = screen_cover().cover_scroll_;
        screen_cover().dialog_under_on_ = true;
    } else if ((up && !dialog_now) || (!up && screen_cover().cover_.get_drawn() != Cover::Over::kRestyled)) {
        screen_cover().dialog_under_on_ = false;
    }
}

// Once a frame while a cover is on (and ours isn't up): off once the screen the hand-off went to is ready. When it ends
// with nothing restyled, the original's elements come back the same frame (before_screen_layout).
void update_cover(float dt)
{
    if (!screen_cover().cover_.get_on()) {
        return;
    }
    bool in_dialog = false;
    const UiWidget* active = active_menu(&in_dialog);
    Cover::Now now;
    now.target_ready_ = menu_mirror().mirror_.get_up();
    now.gameplay = (current_load_state() == 0U) || loading_screen_up() || (ext::game_owner() != nullptr) ||
                   (!in_front_end() && !get_paused() && (active == nullptr));
    now.screen = active;
    const char* why = nullptr;
    if (!screen_cover().cover_.tick_frame(now, dt, &why)) {
        get_log("new front end: cover off - %s (%.2f s)", why ? why : "?", screen_cover().cover_.get_instant());
    }
}

void free_device_objects();

// Ours up: the screen a menu's item asked for (NewFrontend_Open), on its root - Main in the front end, Pause in a level
// (never shown: back at it, ours goes aside). `anchor`: the original screen up under it (or None).
void get_show(Anchor anchor)
{
    load_catalogue();
    if (new_frontend_state().open_screen_ == Screen::kMain) {
        change_phase(State::kAway);
        return;
    }
    const Screen root = in_front_end() ? Screen::kMain : Screen::kFreeze;
    const std::vector<Screen> stack = {root, new_frontend_state().open_screen_};
    const LevelsFor levels = new_frontend_state().open_levels_;
    new_frontend_state().open_root_ = root;
    new_frontend_state().shown_back_ = new_frontend_state().open_back_;
    const uint32_t group = new_frontend_state().open_group_;
    new_frontend_state().open_screen_ = Screen::kMain;
    new_frontend_state().open_back_ = 0;
    new_frontend_state().open_group_ = 0;
    hide_root(true);
    new_frontend_state().anchor_ = anchor;
    menu_mirror().left_original_ = nullptr;
    if (screen_cover().cover_.get_on()) {
        get_log("new front end: cover off - ours up");
    }
    screen_cover().cover_.halt();
    if (menu_mirror().mirror_.get_up()) {
        get_log("new front end: the restyled screen gone (ours up)");
    }
    menu_mirror().mirror_.get_reset();
    menu_mirror().mirror_hits_.clear();
    if (levels == LevelsFor::kGame && !new_frontend_state().game_levels_.sections().empty()) {
        // (the game's own level select: its levels as read, the level played selected)
        std::string current;
        for (const StageMap& stage : new_frontend_state().game_levels_.sections().front().levels) {
            if (current.empty() && name_hash(stage.load.c_str()) == current_load_state()) {
                current = stage.load;
            }
        }
        menu_state().get_reset(&new_frontend_state().game_levels_, new_frontend_state().game_views_, current, stack, levels);
    } else {
        menu_state().get_reset(&new_frontend_state().catalogue_, get_views(levels == LevelsFor::kNet),
                               new_frontend_state().saved_.last_level_, stack, levels);
    }
    load_option_values();
    if (stack.back() == Screen::kOptions && group != 0U) {
        // (an item that is one tab of the options - a career's SOUND OPTIONS: that tab up; Back still leaves the screen)
        const std::vector<options::GroupSet>& tabs = options::bunches();
        for (size_t tab = 0; tab < tabs.size(); ++tab) {
            if (name_hash(core::at(tabs, tab).id) == group) {
                menu_state().set_option_group(static_cast<int>(tab));
            }
        }
    }
    // A fresh ini - no graphics choice made yet: the first time the options are opened, the guided setup comes up (once
    // a run; a choice, or the installer's, ends it for good - options::first_run).
    static bool s_guided_offered = false;
    if (stack.back() == Screen::kOptions && root == Screen::kMain && !s_guided_offered &&
        !config::current().on("automation") && options::first_run(config::ini_values(read_text(ini_path())))) {
        s_guided_offered = true;
        guided_show(options::GuidedStep::kLook);
    }
    new_frontend_state().skater_name_ = root == Screen::kFreeze ? std::string() : get_skater_name();
    new_frontend_state().hits_.clear();
    change_phase(State::kShown);
}

} // namespace
namespace internal {

void run_action(modules::FrontEnd* front_end, const ActStep& action)
{
    switch (action.kind) {
    case ActionKind::kNone:
        return;
    case ActionKind::kMoveSound:
        get_sound("generic_menu_up_or_down_sound", "up");
        return;
    case ActionKind::kChooseSound:
        get_sound("generic_menu_pad_choose_sound");
        return;
    case ActionKind::kBackSound:
        get_sound("generic_menu_pad_back_sound");
        return;
    case ActionKind::kGameOptions: {
        get_sound("generic_menu_pad_choose_sound");
        {
            // (GAME OPTIONS as the pause menu's / main menu's own item opens it - its script, the screen it makes
            // restyled; ours aside)
            const char* script = in_front_end() ? "create_setup_options_menu" : "create_options_menu";
            get_log("new front end: the game options (%s)", script);
            change_phase(State::kAway);
            new_frontend_state().shown_back_ = 0;
            script::spawn_script(name_hash(script), nullptr);
            // (ours stays drawn until the game's options screen is up: no frame of the root menu behind - the user's
            // report, 2026-11-02)
            start_cover(Cover::Over::kOurs, "the game options");
            return;
        }
    }
    case ActionKind::kOption:
        apply_option(action);
        get_sound("generic_menu_up_or_down_sound", "up");
        return;
    case ActionKind::kGuidedOpen:
        get_sound("generic_menu_pad_choose_sound");
        guided_show(options::GuidedStep::kLook);
        return;
    case ActionKind::kGuided: {
        get_sound("generic_menu_pad_choose_sound");
        const auto step = static_cast<options::GuidedStep>(action.option);
        const config::Capabilities& caps = config::current_inputs().caps;
        const std::string text = read_text(ini_path());
        const std::vector<std::pair<int, std::string>> changes =
            options::guided_writes(step, action.value, config::ini_values(text), caps);
        if (!changes.empty()) {
            write_options(changes, text_tools::kGuidedTitle);
        }
        const options::GuidedStep next = options::guided_next(step, action.value, caps);
        guided_show(next);
        if (next == options::GuidedStep::kNone) {
            edit_session().options_note_ = text_tools::kGuidedDone;
        }
        return;
    }
    case ActionKind::kGuidedBack: {
        get_sound("generic_menu_pad_back_sound");
        const auto step = static_cast<options::GuidedStep>(action.option);
        guided_show(step == options::GuidedStep::kUpscaling ? options::GuidedStep::kQuality
                    : step == options::GuidedStep::kQuality ? options::GuidedStep::kLook
                                                            : options::GuidedStep::kNone);
        return;
    }
    case ActionKind::kSkate: {
        std::string why;
        if (action.levels == LevelsFor::kNet) {
            choose_net_level(action.load);
            return;
        }
        if (action.levels == LevelsFor::kGame) {
            choose_game_level(front_end, action.load);
            return;
        }
        if (action.levels == LevelsFor::kFreeze) {
            // (the pause menu's change of level, as its level select does it)
            get_log("new front end: change level to %s", action.load.c_str());
            hide_root(false);
            gsl::owner<script::Struct*> params = script::new_struct();
            params->put_name_key(checksums::Name{name_hash("level")}, name_hash(action.load.c_str()));
            script::spawn_script(name_hash("level_select_change_level"), params);
            params->get_clear();
            script::delete_struct(params);
            new_frontend_state().launch_level_ = current_load_state();
            change_phase(State::kLaunching);
            return;
        }
        if (begin_level::read_in(action.load.c_str(), &why)) {
            new_frontend_state().saved_.last_level_ = action.load;
            menu_state().set_last_level(action.load);
            save_state();
            new_frontend_state().launch_level_ = current_load_state();
            if (action.levels == LevelsFor::kEdit) {
                edit_session().edit_ = Edit::kWaitLevel;
                edit_session().edit_time_ = 0.0F;
                edit_session().edit_frames_ = edit_session().edit_presses_ = 0;
                get_log("new front end: the level editor opens once %s is up", action.load.c_str());
            }
            change_phase(State::kLaunching);
        } else {
            get_log("new front end: %s didn't start: %s", action.load.c_str(), why.c_str());
            menu_state().cancel_launch();
        }
        return;
    }
    }
}

} // namespace internal
namespace {

// --- the Level Editor from the Create screen ---

void edit_update(modules::FrontEnd* front_end, float dt)
{
    if (edit_session().edit_ == Edit::kDisengaged) {
        return;
    }
    edit_session().edit_time_ += dt;
    if (edit_session().edit_time_ > kEditOpenTimeoutSeconds) {
        get_log("new front end: the level editor didn't open in 60 s - free skate as it is");
        edit_session().edit_ = Edit::kDisengaged;
        return;
    }
    const bool in_level = (current_load_state() != 0U) && !in_front_end() &&
                          (objects::find_object(kSkater) != nullptr) && !loading_screen_up();
    if (!in_level) {
        edit_session().edit_frames_ = 0;
        return;
    }
    if (edit_session().edit_ == Edit::kWaitLevel) {
        edit_session().edit_frames_ = get_paused() ? 0 : edit_session().edit_frames_ + 1;
        if (edit_session().edit_frames_ < kEditSettleFrames) {
            return;
        }
        // Start, as the player presses it: handle_start_pressed pauses and makes the pause menu.
        modules::send_menu_pad_event(front_end, modules::FrontEnd::kPadStart);
        ++edit_session().edit_presses_;
        edit_session().edit_ = Edit::kWaitPause;
        edit_session().edit_frames_ = 0;
        return;
    }
    // (kWaitPause) the pause menu up with its LEVEL EDITOR: chosen.
    if (!get_paused()) {
        if (++edit_session().edit_frames_ >= kEditPauseMenuFrames && edit_session().edit_presses_ < 3) {
            modules::send_menu_pad_event(front_end, modules::FrontEnd::kPadStart);
            ++edit_session().edit_presses_;
            edit_session().edit_frames_ = 0;
        }
        return;
    }
    if (++edit_session().edit_frames_ < kEditChooseFrames) {
        return;
    }
    edit_session().edit_ = Edit::kDisengaged;
    if (UiWidget* item = game_screens::get_find(name_hash("menu_level_editor"))) {
        get_log("new front end: the pause menu's LEVEL EDITOR chosen");
        game_screens::launch_pad(front_end, modules::FrontEnd::kPadChoose, item);
    } else {
        get_log("new front end: no LEVEL EDITOR in the pause menu (refused here?) - the pause menu as it is");
    }
}

// --- the ImGui context ---

// NOT ORIGINAL grouping - the drawing context and the fonts, and whether making them failed (were globals). Made on
// first use, never destroyed (draw_context()).
struct DrawContext {
    ImGuiContext* context_ = nullptr;
    bool context_failed_ = false;
    paint::FontFiles fonts_{};
    bool fonts_resolved_ = false;
};

DrawContext& draw_context()
{
    static core::NoDestroy<DrawContext> state;
    return state.get();
}

bool begin_context(ImGuiContext** previous)
{
    *previous = ImGui::GetCurrentContext();
    if (!draw_context().context_) {
        if (draw_context().context_failed_) {
            return false;
        }
        draw_context().context_ = ImGui::CreateContext();
        ImGui::SetCurrentContext(draw_context().context_);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        // (the cursor is the game's - mouse_menus shows it in the front end; ImGui leaves it alone)
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoKeyboard;
        if (!ui_backend::prepare_all()) {
            ImGui::DestroyContext(draw_context().context_);
            draw_context().context_ = nullptr;
            draw_context().context_failed_ = true;
            ImGui::SetCurrentContext(*previous);
            get_log("new front end: ImGui couldn't start on the game's window / device - not drawn");
            return false;
        }
    }
    ImGui::SetCurrentContext(draw_context().context_);
    return true;
}

void end_context(ImGuiContext* previous) { ImGui::SetCurrentContext(previous); }

void free_device_objects()
{
    free_art();
    paint::release_bitmap_lines();
    if (!draw_context().context_) {
        return;
    }
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(draw_context().context_);
    ui_backend::invalidate_context_objects();
    ImGui::SetCurrentContext(previous);
}

} // namespace
namespace internal {

Awaiting& stored_pending()
{
    static core::NoDestroy<Awaiting> pending;
    return pending.get();
}

bool shown_and_idle(Screen screen)
{
    return new_frontend_state().state_ == State::kShown && !menu_state().occupied() && menu_state().get_shown() == screen;
}

// The things the channel never does through ours: anything online (none of ours goes online now - the game's ONLINE
// item is the game's; kept for the commands' shape).
bool get_refused(Screen screen, const std::string& item)
{
    (void)screen;
    (void)item;
    return false;
}

} // namespace internal

bool is_switched_on()
{
    // (always - the original's look is never shown, round NEWUI; only not in the editor mode: the level editor's window
    // has the screen, the game's front end is never shown - engine/sys/editor_mode.h)
    static const bool kEnabled = !sys::editor_mode::on();
    return kEnabled;
}

bool menus_from_overlay() { return true; }

void prepare_all()
{
    if (!is_switched_on()) {
        return;
    }
    input::add_event_handler(handle_event);
    get_log("new front end: on");
}

bool showing() { return new_frontend_state().state_ == State::kShown || new_frontend_state().state_ == State::kLaunching; }

// (while a cover is on, the screen under it is hidden: no presses reach it blind - a few frames, 3 s at most)
bool blocks_game_input() { return is_switched_on() && (showing() || new_frontend_state().guard_ || screen_cover().cover_.get_on()); }

namespace {

// A tool's own UI has the screen: ours aside - not drawn, nothing restyled, nothing covered.
void step_aside_for_tool()
{
    if (new_frontend_state().state_ != State::kIdle && new_frontend_state().state_ != State::kAway) {
        get_log("new front end: the level editor is up - ours aside");
        change_phase(State::kAway);
    }
    if (screen_cover().cover_.get_on()) {
        get_log("new front end: cover off - the level editor is up");
    }
    screen_cover().cover_.halt();
    if (menu_mirror().mirror_.get_up()) {
        menu_mirror().mirror_.get_reset();
        menu_mirror().mirror_hits_.clear();
    }
    new_frontend_state().events_.clear();
    menu_mirror().mirror_events_.clear();
    hide_root(false);
}

// Ours idle or aside: back to idle in a level with nothing to show; shown when it can be; else the restyled
// screen's mouse.
void tick_aside(modules::FrontEnd* front_end, Anchor anchor, bool usable)
{
    if ((current_load_state() == 0U) ||
        (!in_front_end() && anchor == Anchor::kNone && new_frontend_state().state_ == State::kAway && !get_paused())) {
        if (new_frontend_state().state_ != State::kIdle) {
            change_phase(State::kIdle);
            free_device_objects();
        }
    }
    if (usable) {
        get_show(anchor);
        keep_root_hidden();
        return;
    }
    // (the restyled screen and the cover are kept by before_screen_layout; the mouse over the restyled screen here)
    if (menu_mirror().mirror_.get_up()) {
        mirror_mouse(front_end);
    } else {
        menu_mirror().mirror_events_.clear();
    }
    keep_root_hidden();
}

// A level starting from ours: idle once it has started, or back to the menus after 30 seconds.
void tick_launching(float dt)
{
    menu_state().tick(dt);
    if ((new_frontend_state().launch_level_ == kLoadMainMenu && !in_front_end()) ||
        (new_frontend_state().launch_level_ != kLoadMainMenu &&
         current_load_state() != new_frontend_state().launch_level_) ||
        (new_frontend_state().launch_level_ != kLoadMainMenu && loading_screen_up())) {
        change_phase(State::kIdle);
        free_device_objects();
    } else if (new_frontend_state().state_time_ > kLevelStartTimeoutSeconds) {
        get_log("new front end: the level didn't start in 30 seconds - back to the menus");
        menu_state().cancel_launch();
        change_phase(State::kIdle);
    }
}

// The original's screen changed on its own: ours aside - back when an anchor is up.
void step_aside_from_screen(Anchor anchor, bool usable)
{
    // (the original's screen changed on its own: ours aside - back when an anchor is up)
    if (anchor == Anchor::kNone && !in_front_end() && !get_paused()) {
        change_phase(State::kIdle);
        free_device_objects();
    } else if (usable && anchor != Anchor::kNone) {
        get_show(anchor);
    } else {
        change_phase(State::kAway);
        // (a dialog over the anchor, a sub-screen over the pause menu...: ours stays on screen until it is ready)
        if ((current_load_state() != 0U) && !loading_screen_up()) {
            start_cover(Cover::Over::kOurs, "the original's screen changed under ours");
        }
    }
}

} // namespace

void tick_frame(modules::FrontEnd* front_end)
{
    if (!is_switched_on()) {
        return;
    }
    auto now = std::chrono::steady_clock::now();
    float dt = menu_tick().ticked_ ? std::chrono::duration<float>(now - menu_tick().last_tick_).count() : 0.0F;
    menu_tick().last_tick_ = now;
    menu_tick().ticked_ = true;
    dt = std::clamp(dt, 0.0F, kMaxFrameSeconds);
    new_frontend_state().state_time_ += dt;
    load_catalogue();
    note_level_loaded();
    update_session(dt);
    edit_update(front_end, dt);

    if (new_frontend_state().guard_) {
        new_frontend_state().guard_time_ += dt;
        const input::KeyState keys = input::keys();
        const bool held = get_key_down(keys, SDL_SCANCODE_RETURN) || get_key_down(keys, SDL_SCANCODE_KP_ENTER) ||
                          get_key_down(keys, SDL_SCANCODE_SPACE) || get_key_down(keys, SDL_SCANCODE_ESCAPE) ||
                          get_key_down(keys, SDL_SCANCODE_BACKSPACE) || new_frontend_state().buttons_down_ > 0 ||
                          left_button_down();
        if (!held || new_frontend_state().guard_time_ > kGuardSeconds) {
            new_frontend_state().guard_ = false;
        }
    }

    // A tool's own UI has the screen (the level editor - its Dear ImGui screens, or its old HUD of screen elements):
    // ours steps aside completely - not drawn, nothing restyled, nothing covered, the original's elements as the tool
    // left them - and comes back only once the pause menu really is back (the user's report of 2026-10-25: our pause
    // menu stayed drawn over the level editor - its hand-off never finished, as this isn't called while the editor
    // runs... its extension's menu_frame calls it then too, for this).
    if (ext::game_owner() != nullptr) {
        step_aside_for_tool();
        return;
    }

    watch_net_level_select();
    Anchor anchor = game_screens::at_hand(front_end);
    // The menu the pad reaches now: a dialog box over an anchor, or another menu over the pause menu (a sub-screen that
    // keeps pause_vmenu - VIEW GOALS, the level select...), and ours isn't over it (the dialog / screen is restyled, or
    // left as it is).
    bool in_dialog = false;
    const UiWidget* active = active_menu(&in_dialog);
    const bool pause_active = (active == nullptr) || id_of_element(active) == name_hash("pause_vmenu");
    (void)pause_active;
    // (every menu is the game's, restyled - ours only for a screen a menu's item asked for, while that is up)
    const bool usable =
        (current_load_state() != 0U) && !loading_screen_up() && !in_dialog &&
        edit_session().edit_ == Edit::kDisengaged &&
        (new_frontend_state().open_screen_ != Screen::kMain || new_frontend_state().state_ == State::kShown);

    switch (new_frontend_state().state_) {
    case State::kIdle:
    case State::kAway:
        tick_aside(front_end, anchor, usable);
        return;
    case State::kLaunching:
        tick_launching(dt);
        return;
    case State::kShown:
        break;
    }
    keep_root_hidden();
    if (menu_state().get_shown() == new_frontend_state().open_root_ && !menu_state().occupied()) {
        // (back from the screen a menu's item asked for: that menu - the game's, restyled - again, or the script it
        // gave for Back when its menu went - the skate shop's)
        get_log("new front end: back from our screen%s",
                (new_frontend_state().shown_back_ != 0U) ? " - its back script" : "");
        change_phase(State::kAway);
        if (menu_state().levels_purpose() == LevelsFor::kNet) { // (the game's select under ours until its script goes)
            start_cover(Cover::Over::kOurs, "back from a network game's level select");
        }
        if (menu_state().levels_purpose() == LevelsFor::kGame) {
            // (the game's own select's Back: its menu's pad_back - level_select_menu_exit, the pause menu again)
            start_cover(Cover::Over::kOurs, "back from the game's level select");
            game_screens::launch_pad(front_end, modules::FrontEnd::kPadBack, game_screens::get_find(name_hash("level_menu")));
        }
        if (new_frontend_state().shown_back_ != 0U) {
            script::spawn_script(new_frontend_state().shown_back_, nullptr);
        }
        new_frontend_state().shown_back_ = 0;
        return;
    }
    if (!usable) {
        step_aside_from_screen(anchor, usable);
        return;
    }
    std::vector<input::Event> events;
    events.swap(new_frontend_state().events_);
    for (const input::Event& widget : events) {
        handle_queued(front_end, widget);
        if (new_frontend_state().state_ != State::kShown) {
            return;
        }
    }
    if (stick_repeat().repeat_.direction >= 0) {
        stick_repeat().repeat_.wait -= dt;
        if (stick_repeat().repeat_.wait <= 0.0F) {
            stick_repeat().repeat_.wait += kRepeatEvery;
            press_direction(front_end, static_cast<Intake>(stick_repeat().repeat_.direction));
        }
    }
    // The automation channel's command waiting for its screen.
    if (stored_pending().active && shown_and_idle(stored_pending().screen)) {
        stored_pending().active = false;
        if (menu_state().select_id(stored_pending().item)) {
            get_log("new front end: automation - %s/%s %s", get_screen_name(stored_pending().screen), stored_pending().item.c_str(),
                    stored_pending().confirm ? "chosen" : "selected");
            stored_pending().result = "ok";
            if (stored_pending().confirm) {
                run_action(front_end, menu_state().get_press(Intake::kConfirm));
            }
        } else {
            stored_pending().result = "error: no item " + stored_pending().item + " on " + get_screen_name(stored_pending().screen);
            get_log("new front end: automation - %s", stored_pending().result.c_str());
        }
    }
    if (new_frontend_state().state_ == State::kShown) {
        run_action(front_end, menu_state().tick(dt));
    }
}

bool owns_mouse() { return is_switched_on() && !showing() && menu_mirror().mirror_.get_up(); }

namespace {

// (round GAMEUI) The style's frame: its clock and the menu voice (once).
void update_style(float dt)
{
    static bool s_voice = false;
    if (!s_voice) {
        style::install_voice();
        s_voice = true;
    }
    style::advance(dt);
}

// The skin - the ported career whose screens are up names its own (`skin`, the overlay's ported_careers -
// make_menu_level; round CAREERUI2: ported_career::shown_entry - the active career, or the one whose menu is up before
// it begins: one career, one look on all its screens), else the house's -, the menu voice on while a screen of ours is
// up, and the skin's open sound when one comes up. Called once the frame's screens are known (after update_mirror).
// (round SKATERUI) A screen's look is the one in force when that screen came up - latched at each open, never changed
// under a screen already up: THUG2's CAREER list was drawn in THPS4's look (its fonts, its orange) for the frames
// between choosing THPS4 CAREER - PortedCareer_ShowMenu - and the career's own menu coming up, and again for the frames
// of a Back before the CAREER list came back.
void choose_skin()
{
    const bool ours = showing() || menu_mirror().mirror_.get_up();
    static int s_opens = -1;
    // (round EDMAKE4: the career latched by its id - its entry is looked up each frame: Levels.qb, where the entries
    // are, is read again by an import or New Level while screens are up)
    static uint32_t s_career = 0;
    const int opens = menu_mirror().mirror_.opens() + menu_state().opens();
    if (opens != s_opens) {
        // (round CAREERSHOP) only a career's screen takes its look: THUG2's main menu is never a career's, whatever
        // career state is left over under it (the first launch after an overlay rebuild drew the main menu in THPS4's
        // skin)
        const bool main_menu = showing() && menu_state().get_shown() == Screen::kMain;
        s_career = main_menu ? 0U : ported_career::shown_career();
    }
    script::Struct* entry = ported_career::entry_of(s_career);
    const char* skin = nullptr;
    if (entry != nullptr) {
        entry->fetch_text(name_hash("skin"), &skin, 0);
    }
    style::use_skin(skin != nullptr ? skin : "", entry);
    style::set_voice_on(ours);
    if (ours && s_opens >= 0 && opens != s_opens) {
        const bool pause = menu_mirror().mirror_.get_up() && menu_mirror().mirror_.get_shown().kind == mirror::Kind::kFreeze;
        style::play_open(pause);
    }
    s_opens = opens;
}

// (round UISKATER) The skater beside the list (new_frontend_skater.h): while a list screen restyled from the game's -
// the pause menu, a plain list, a menu - is up over a level (not an editor's), standing in its spot right of the list.
// (round SKATERUI2, D-100) Not in a ported career whose game drew no skater beside its pause menus - its entry's
// pause_skater=0 (the content pipeline's career_pause.ts: its game's pause screens' facts).
bool career_shows_skater()
{
    script::Struct* entry = ported_career::active_entry();
    int shown = 1;
    if (entry != nullptr) {
        entry->fetch_int_value(name_hash("pause_skater"), &shown, 0);
    }
    return shown != 0;
}

void update_skater(float dt, bool allowed)
{
    int w = 0;
    int height = 0;
    ui_backend::window_size(&w, &height);
    bool wanted = false;
    const mirror::Tracker& tracker = menu_mirror().mirror_;
    // (round CASSETTE2) a front-end level's own lists - THUG2's main menu's, a career's front end's (THPS3's shop, THPS4's,
    // ported_career::is_front_end_level), where the level's own skater stands - have none; a pause menu there (THPS4's
    // practice, skated in its shop) is over play and has him, as every career's pause menu. (round T1BEDROOM) So does a
    // level the running career's game made a front end (ported_career::is_career_front_end - THUG1's CAS room, whose
    // create options stand the room's own skater posed beside them, set_cas_cam): a second, menu skater was drawn into
    // the room there.
    const uint32_t load = current_load_state();
    const bool front_end_level = load == kLoadMainMenu || ported_career::is_front_end_level(load) ||
                                 ported_career::is_career_front_end(load);
    if (allowed && !showing() && tracker.get_up() && !loading_screen_up() && load != 0U &&
        (!front_end_level || get_paused()) && career_shows_skater()) {
        const mirror::View& v = tracker.get_shown();
        wanted = v.over_game_ && !v.editor &&
                 (v.kind == mirror::Kind::kFreeze || v.kind == mirror::Kind::kLinkChain || v.kind == mirror::Kind::kMenu);
    }
    const TickCycle frame = fit_frame(static_cast<float>(w), static_cast<float>(height));
    const skater::WindowBox spot = {.left = frame.get_x(paint::kSkaterSpotLeft),
                                    .top = frame.get_y(paint::kSkaterSpotTop),
                                    .right = frame.get_x(paint::kSkaterSpotRight),
                                    .bottom = frame.get_y(paint::kSkaterSpotBottom)};
    skater::update(wanted, static_cast<float>(w), static_cast<float>(height), spot, dt);
}

} // namespace

void before_screen_layout()
{
    // (the level editor: Update steps ours aside and gives the original's elements back)
    if (!is_switched_on() || (ext::game_owner() != nullptr)) {
        update_skater(0.0F, false);
        return;
    }
    static std::chrono::steady_clock::time_point s_last;
    static bool s_any = false;
    auto clock = std::chrono::steady_clock::now();
    const float dt = s_any ? std::clamp(std::chrono::duration<float>(clock - s_last).count(), 0.0F, 0.25F) : 0.0F;
    s_last = clock;
    s_any = true;
    update_style(dt);
    update_skater(dt, true);
    const bool front_end = in_front_end() && !loading_screen_up();
    if (front_end && !screen_cover().front_end_was_) {
        screen_cover().awaiting_front_end_ = true;
        screen_cover().await_time_ = 0.0F;
    }
    screen_cover().front_end_was_ = front_end;
    if (new_frontend_state().state_ == State::kLaunching) {
        choose_skin();
        return; // (a level starting: the original's elements as the launch left them)
    }
    watch_net_level_select();
    if (new_frontend_state().state_ == State::kIdle || new_frontend_state().state_ == State::kAway) {
        update_mirror(dt, true);
        update_cover(dt);
    }
    choose_skin();
    if (screen_cover().awaiting_front_end_) {
        screen_cover().await_time_ += dt;
        const bool left_original =
            (active_menu() != nullptr) && !screen_cover().mirror_would_restyle_ && screen_cover().hold_frames_ == 0;
        if (!front_end || menu_mirror().mirror_.get_up() || showing() || left_original || screen_cover().await_time_ > kAwaitAtMost) {
            const char* first_screen = "none";
            if (menu_mirror().mirror_.get_up() || showing()) {
                first_screen = "ours";
            } else if (left_original) {
                first_screen = "an original screen";
            }
            get_log("new front end: the front end's first screen is up after %.2f s (%s)", screen_cover().await_time_,
                    first_screen);
            startup_timeline::mark("the new front end's first screen up -", first_screen); // (round FEHOME3)
            screen_cover().awaiting_front_end_ = false;
        }
    }
    // (round LIVEMENU) The start-up's animation gives way to the first screen the player can use - ours, or a restyled
    // one with something to choose (a message that only passes, "Checking ...", has no rows: the animation stays over it).
    static bool s_menu_seen = false;
    if (!s_menu_seen && front_end &&
        (showing() || (menu_mirror().mirror_.get_up() && !menu_mirror().mirror_.get_shown().rows.empty()))) {
        s_menu_seen = true;
        startup_timeline::mark("the first menu up, the level live behind it");
        boot_splash::finish();
        fs::boot_files::end(true); // (round FASTBOOT2)
    }
    // Decided here, before the screen elements are laid out for this frame's drawing: whatever the scripts made since
    // the last frame (the pause menu, a dialog, the main menu) is hidden before it is ever drawn.
    const bool net_levels_asked = new_frontend_state().open_screen_ == Screen::kLevels &&
                                  (new_frontend_state().open_levels_ == LevelsFor::kNet ||
                                   new_frontend_state().open_levels_ == LevelsFor::kGame);
    if (new_frontend_state().state_ == State::kShown || menu_mirror().mirror_.get_up() || screen_cover().cover_.get_on() || screen_cover().hold_frames_ > 0 ||
        screen_cover().awaiting_front_end_ || net_levels_asked) {
        hide_root(true);
        keep_root_hidden(); // (a script that scaled root_window back since - create_pause_menu's unhide_root_window)
    } else if (new_frontend_state().root_hidden_) {
        hide_root(false); // (nothing of ours over the original's elements any more: they're back)
    }
}

namespace {

// The pause menus' level and session (the level as the data names it; the session so far).
paint::Extras pause_extras()
{
    paint::Extras extras;
    const Section* section = nullptr;
    if (const StageMap* level = level_played(&section)) {
        extras.level_name_ = level->name;
        extras.level_kicker_ = section->tab;
        extras.level_colour_ = section->colour;
        extras.level_art_ = current_art(*level);
    }
    extras.session.seconds = session_state().seconds;
    extras.session.best_combo_ = session_state().best_combo_;
    if (session_state().gaps_total_ > 0) {
        extras.session.gaps = static_cast<int>(session_state().gaps_landed_.size());
        extras.session.gaps_total_ = session_state().gaps_total_;
    }
    return extras;
}

// The last level played, as the data names it ("": none, or not in the data) - the main menu's Continue.
std::string continue_level_name()
{
    if (new_frontend_state().saved_.last_level_.empty() || !new_frontend_state().catalogue_ok_) {
        return {};
    }
    // (round CAREERSHOP2: a career's front-end level kept by a build from before - no level played)
    if (ported_career::is_front_end_level(name_hash(new_frontend_state().saved_.last_level_.c_str()))) {
        return {};
    }
    const std::optional<LevelPlace> place = new_frontend_state().catalogue_.get_find(new_frontend_state().saved_.last_level_);
    if (!place) {
        return {};
    }
    return core::at(core::at(new_frontend_state().catalogue_.sections(), place->section).levels, place->level).name;
}

} // namespace
namespace internal {

// Continue (the restyled main menu's X / R, or its hint clicked): the last level played, in free skate.
void continue_last_level(modules::FrontEnd* front_end)
{
    if (continue_level_name().empty()) {
        return;
    }
    get_sound("generic_menu_pad_choose_sound");
    ActStep skate{.kind = ActionKind::kSkate};
    skate.levels = LevelsFor::kFreeSkate;
    skate.load = new_frontend_state().saved_.last_level_;
    get_log("new front end: continue - %s", skate.load.c_str());
    hide_root(false);
    run_action(front_end, skate);
}

} // namespace internal
namespace {

// What a restyled screen needs besides the menu read: the pause menus' level and session, the levels' data for the
// items' art, the main menu's Continue level.
paint::Extras restyle_extras()
{
    paint::Extras extras = pause_extras();
    // (round UISKATER: where the skater beside the list is seen - the dim cut away around it)
    int w = 0;
    int height = 0;
    ui_backend::window_size(&w, &height);
    skater::WindowBox seen;
    if (skater::seen(static_cast<float>(w), static_cast<float>(height), &seen)) {
        extras.skater_spot_ = {.on = true, .left = seen.left, .top = seen.top, .right = seen.right, .bottom = seen.bottom,
                               .amount = seen.amount};
    }
    extras.art = art_for;
    extras.sprite = sprite_for;
    extras.catalogue = new_frontend_state().catalogue_ok_ ? &new_frontend_state().catalogue_ : nullptr;
    extras.continue_name_ = continue_level_name();
    // (round SHOPCAM: the side of the view the skater stands on - the skater select's panel goes on the other)
    extras.skater_side_ = ported_career::front_end_models::home_skater_side();
    // (round SHOPCAM3, D-116: the side the screen's focus stands on - the career level list's side column the other)
    extras.focus_side_ = ported_career::front_end_models::focus_side();
    extras.front_end_backdrop_ = in_front_end() && screens_over_level();
    return extras;
}

// --- the script commands (the overlay's menu items) ---

// NewFrontend_Item item=on | restart | levels | options | editor: whether the overlay's menus make that item of ours -
// on: the new front end's main menu (its items, our Career menu); RESTART (free skate's pause menu); CHANGE LEVEL /
// the skate shop's Play Level opening our level select (free skate, with the levels' data); OPTIONS (ours); LEVEL
// EDITOR (Create-a-modes: only in the editor mode, where the new front end is off - so never now - and its scripts). False while the new front end is off, and in
// network games: the menus as they were.
bool cfunc_item(script::Struct* params, script::Context /*context*/)
{
    if (!is_switched_on() || game_screens::net_session()) {
        return false;
    }
    uint32_t item = 0;
    if (params) {
        params->read_hash_value(name_hash("item"), &item, 0);
    }
    const std::string mode = game_screens::active_ruleset_label();
    const bool free_skate = mode == "freeskate" || mode == "singlesession";
    const bool levels = new_frontend_state().catalogue_ok_ && !new_frontend_state().catalogue_.sections().empty();
    if (item == name_hash("on")) {
        return true;
    }
    if (item == name_hash("restart")) {
        return !in_front_end() && free_skate;
    }
    if (item == name_hash("levels")) {
        return free_skate && levels;
    }
    if (item == name_hash("options")) {
        return true;
    }
    if (item == name_hash("editor")) {
        return in_front_end() && levels && sys::editor_mode::on() && is_script(name_hash("level_editor_enter"));
    }
    return false;
}

// NewFrontend_Open screen=levels | editlevels | options [back=<script>] [group=<options tab>]: our screen (the menu's item chose it: its own
// sound played) - shown the next frame over whatever is up; closed with Back to the restyled menu it came from, or
// `back` spawned (its menu went: the skate shop's).
bool cfunc_show_new_frontend(script::Struct* params, script::Context /*context*/)
{
    uint32_t screen = 0;
    uint32_t back = 0;
    if (!is_switched_on() || !params || !params->read_hash_value(name_hash("screen"), &screen, 0)) {
        return false;
    }
    params->read_hash_value(name_hash("back"), &back, 0);
    uint32_t group = 0;
    params->read_hash_value(name_hash("group"), &group, 0);
    const bool levels = new_frontend_state().catalogue_ok_ && !new_frontend_state().catalogue_.sections().empty();
    if (screen == name_hash("levels") && levels) {
        new_frontend_state().open_screen_ = Screen::kLevels;
        new_frontend_state().open_levels_ = in_front_end() ? LevelsFor::kFreeSkate : LevelsFor::kFreeze;
    } else if (screen == name_hash("editlevels") && levels) {
        new_frontend_state().open_screen_ = Screen::kLevels;
        new_frontend_state().open_levels_ = LevelsFor::kEdit;
    } else if (screen == name_hash("options")) {
        new_frontend_state().open_screen_ = Screen::kOptions;
    } else {
        return false;
    }
    new_frontend_state().open_back_ = back;
    new_frontend_state().open_group_ = screen == name_hash("options") ? group : 0U;
    get_log("new front end: %s asked for%s", get_screen_name(new_frontend_state().open_screen_),
            (back != 0U) ? " (with a back script)" : "");
    return true;
}

} // namespace

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "NewFrontend_Item", .function = &cfunc_item},
        {.name = "NewFrontend_Open", .function = &cfunc_show_new_frontend},
    });
    script::install_script_functions(kFunctions);
}

void blit()
{
    // (never over a tool's own UI: the level editor - Update steps ours aside)
    if (!is_switched_on() || (ext::game_owner() != nullptr) ||
        (!showing() && !menu_mirror().mirror_.get_up() && !screen_cover().cover_.get_on() &&
         !screen_cover().awaiting_front_end_)) {
        return;
    }
    ImGuiContext* previous = nullptr;
    if (!begin_context(&previous)) {
        return;
    }
    int w = 0;
    int height = 0;
    ui_backend::window_size(&w, &height);
    if (w > 0 && height > 0) {
        const TickCycle frame = fit_frame(static_cast<float>(w), static_cast<float>(height));
        const float scale = std::round(frame.scale() * 100.0F) / 100.0F;
        if (!draw_context().fonts_resolved_) {
            draw_context().fonts_ = resolve_fonts();
            draw_context().fonts_resolved_ = true;
        }
        draw_context().fonts_.wear = style::skin().wear;
        // (round UISKATER: a ported career's own menu fonts - its game's bitmap fonts in the overlay, its entry's
        // skin_fonts - while it runs)
        const auto overlay_file = [](const std::string& path) {
            return path.empty() ? std::string() : data_overlay::get_folder() + "\\" + path;
        };
        draw_context().fonts_.display_bitmap = overlay_file(style::skin_font(true));
        draw_context().fonts_.body_bitmap = overlay_file(style::skin_font(false));
        draw_context().fonts_.display_bitmap_scale = style::skin_font_scale(true);
        draw_context().fonts_.body_bitmap_scale = style::skin_font_scale(false);
        draw_context().fonts_.bitmap_lines = style::skin_font_lines();
        if (scale != paint::built_scale() || draw_context().fonts_.wear != paint::built_wear() ||
            draw_context().fonts_.display_bitmap + "|" + draw_context().fonts_.body_bitmap != paint::built_bitmaps()) {
            paint::build_fonts(draw_context().fonts_, scale);
            ui_backend::invalidate_context_objects(); // (the font texture made again)
            // (a face that couldn't be read is drawn in ImGui's own built-in font - build_fonts: the original's look
            // is never brought back for want of a font file)
        }
        ui_backend::new_frame();
        ImGui::NewFrame();
        if (!showing() && !menu_mirror().mirror_.get_up() && !screen_cover().cover_.get_on()) {
            // (the front end come up, its first menu not yet: its ground and the main menu's art)
            paint::get_waiting(frame, static_cast<float>(w), static_cast<float>(height), restyle_extras(), "career");
            ImGui::Render();
            ui_backend::render();
            end_context(previous);
            return;
        }
        if (!showing() && (menu_mirror().mirror_.get_up() || screen_cover().cover_.get_drawn() == Cover::Over::kRestyled)) {
            // (an original screen restyled - phase 3; or, under a cover, the one last up)
            const paint::Extras pause = restyle_extras();
            const mirror::Tracker& drawn = menu_mirror().mirror_.get_up() ? menu_mirror().mirror_ : screen_cover().cover_tracker_;
            if (drawn.get_shown().kind == mirror::Kind::kDialog && !drawn.get_shown().over_game_) {
                // (a dialog in the front end: over the screen it came from, else over the front end's ground and art -
                // never over the 3D scene)
                if (screen_cover().dialog_under_on_) {
                    paint::restyled(screen_cover().dialog_under_, frame, static_cast<float>(w),
                                    static_cast<float>(height), nullptr, &screen_cover().dialog_under_scroll_, &pause);
                } else {
                    paint::get_waiting(frame, static_cast<float>(w), static_cast<float>(height), pause, "career");
                }
            }
            if (menu_mirror().mirror_.get_up()) {
                paint::restyled(menu_mirror().mirror_, frame, static_cast<float>(w), static_cast<float>(height),
                                &menu_mirror().mirror_hits_, &menu_mirror().mirror_scroll_, &pause);
            } else {
                std::vector<paint::Hit> unused;
                paint::restyled(screen_cover().cover_tracker_, frame, static_cast<float>(w), static_cast<float>(height),
                                &unused, &screen_cover().cover_scroll_, &pause);
            }
            ImGui::Render();
            ui_backend::render();
            end_context(previous);
            return;
        }
        paint::Extras extras;
        extras.skater_name_ = new_frontend_state().skater_name_;
        extras.art = art_for;
        extras.sprite = sprite_for;
        extras.records = records_for;
        extras.levels_missing_ = !new_frontend_state().catalogue_ok_;
        extras.restart_pending_ = edit_session().restart_pending_;
        extras.options_note_ = edit_session().options_note_;
        static const bool kShowIniKeys = text::to_int(ini_string("show_ini_keys", "0").c_str()) != 0;
        extras.show_ini_keys_ = kShowIniKeys;
        extras.front_end_backdrop_ = in_front_end() && screens_over_level();
        if (menu_state().over_pause()) {
            const paint::Extras pause = pause_extras();
            extras.level_name_ = pause.level_name_;
            extras.level_kicker_ = pause.level_kicker_;
            extras.level_colour_ = pause.level_colour_;
            extras.level_art_ = pause.level_art_;
            extras.session = pause.session;
        }
        int rows = 0;
        paint::get_screen(menu_state(), frame, static_cast<float>(w), static_cast<float>(height), extras,
                          &new_frontend_state().hits_, &rows);
        if (rows > 0) {
            menu_state().set_visible_rows(rows);
        }
        ImGui::Render();
        ui_backend::render();
    }
    end_context(previous);
}

void device_lost()
{
    if (!draw_context().context_) {
        return;
    }
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(draw_context().context_);
    ui_backend::invalidate_context_objects();
    ImGui::SetCurrentContext(previous);
}

} // namespace frontend::new_frontend
