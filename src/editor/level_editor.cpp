// NOT ORIGINAL - the level editor (ours, added at the user's request; not the game's and not PartyMod's). See
// level_editor.h. This file holds the editor's state, its events, start and stop, the frame's entry and the drawing
// hook; the pieces (geometry / selection / undo / drag / draw / panels / place / requests / commands / keys / pointer / frame / api) are level_editor_<name>.cpp, sharing level_editor_internal.h.

#include "editor/level_editor.h"
#include "editor/level_editor_sets.h"
#include "editor/level_editor_script.h"
#include "editor/level_editor_content.h"
#include "engine/gfx/render_device.h"
#include "engine/pad_input/input_source.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>
#include <utility>
#include <array>
#include "editor/level_editor_fields.h"
#include "editor/level_editor_organize.h"
#include "editor/level_editor_work_rules.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "editor/level_editor_level_props.h"
#include "editor/level_editor_actions.h"
#include "base/core/format.h"
#include "editor/level_editor_arcs.h"
#include "editor/level_editor_camera.h"
#include "editor/level_editor_cameras.h"
#include "editor/level_editor_goals.h"
#include "editor/level_editor_carry.h"
#include "editor/level_editor_checks.h"
#include "editor/level_editor_chains.h"
#include "editor/level_editor_entities.h"
#include "editor/level_editor_faces.h"
#include "editor/level_editor_library.h"
#include "editor/level_editor_surfaces.h"
#include "editor/level_editor_lights.h"
#include "editor/level_editor_look.h"
#include "editor/level_editor_grind_preview.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_open.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_notes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_overlays.h"
#include "editor/level_editor_preview.h"
#include "editor/level_editor_picking.h"
#include "editor/level_editor_play.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_split.h"
#include "editor/level_editor_playtest.h"
#include "game/front_end/front_end.h"
#include "game/rider/test_view.h"
#include "editor/level_editor_prefs.h"
#include "editor/level_editor_ruler.h"
#include "editor/level_editor_scale.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_thumbs.h"
#include "editor/level_editor_transform.h"
#include "editor/level_editor_triggers.h"
#include "editor/level_editor_ui.h"
#include "editor/level_editor_ui_app.h"
#include "editor/level_editor_ux3.h"
#include "editor/level_editor_ux8.h"
#include "editor/level_editor_ux9.h"
#include "editor/level_editor_rotate.h"
#include "editor/level_editor_view.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/gfx/view_cam.h"
#include "engine/gfx/occlusion.h"
#include "engine/gfx/screen.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/qb.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/sys/editor_mode.h"
#include "engine/pad_input/input_event.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/sdl_time.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "base/maths/trig.h"
#include "editor/level_editor_internal.h"

namespace frontend::level_editor {
// What the source file's anonymous namespace held that its pieces share (level_editor_internal.h): visible
// as it was. (In each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::level_editor

namespace frontend::level_editor {
namespace {

constexpr double kWelcomeSeconds = 3.0;
constexpr double kEditedSeconds = 5.0;
constexpr int kMaxRailLogs = 8;             // misplaced rail points logged at most
constexpr float kGroundProbeDepth = 5000.0F;
constexpr float kTinyForwardLength = 0.0001F;

constexpr uint32_t kSegmentColour = 0xFF40E0FF;   // ARGB

constexpr std::uint32_t kPos = 0x7F261953U; // Pos

} // namespace
namespace internal {

FlyCamera& fly_camera()
{
    static core::NoDestroy<FlyCamera> camera;
    return camera.get();
}

DrawnView& drawn_view()
{
    static core::NoDestroy<DrawnView> view;
    return view.get();
}

UnsavedChanges& unsaved_changes()
{
    static core::NoDestroy<UnsavedChanges> changes;
    return changes.get();
}

EditorSession& editor_session()
{
    static core::NoDestroy<EditorSession> session;
    return session.get();
}

// A change not saved yet (undo / redo steps, layouts restored).
void mark_unsaved()
{
    unsaved_changes().unsaved_ = true;
    unsaved_changes().unsaved_load_ = layout::level_loads();
    ++unsaved_changes().changes_;
}

namespace {

uint64_t history_top() { return undo_steps().undo_.empty() ? 0U : undo_steps().undo_.back().history_id; }

} // namespace

void mark_saved()
{
    unsaved_changes().unsaved_ = false;
    unsaved_changes().saved_top_ = history_top();
    unsaved_changes().saved_valid_ = true;
}

void note_history_moved()
{
    if (unsaved_changes().saved_valid_ && history_top() == unsaved_changes().saved_top_) {
        unsaved_changes().unsaved_ = false;
    }
}

void lose_saved_point() { unsaved_changes().saved_valid_ = false; }

int unsaved_steps()
{
    const UnsavedChanges& changes = unsaved_changes();
    if (!changes.unsaved_) {
        return 0;
    }
    const auto& undo = undo_steps().undo_;
    const auto& redo = undo_steps().redo_;
    const auto all = static_cast<int>(undo.size());
    if (!changes.saved_valid_) {
        return std::max(all, 1);
    }
    if (changes.saved_top_ == 0U) {
        return std::max(all, 1); // (saved with no history: every step since)
    }
    // (the saved step still on the undo side: the steps after it; undone past it - on the redo side, newest last -: the
    // redos back to it)
    for (int i = all - 1; i >= 0; --i) {
        if (core::at(undo, static_cast<std::size_t>(i)).history_id == changes.saved_top_) {
            return std::max(all - 1 - i, 1);
        }
    }
    const auto redos = static_cast<int>(redo.size());
    for (int i = redos - 1; i >= 0; --i) {
        if (core::at(redo, static_cast<std::size_t>(i)).history_id == changes.saved_top_) {
            return std::max(redos - i, 1);
        }
    }
    return std::max(all, 1); // (the saved step trimmed off the history)
}

} // namespace internal
namespace {

// (EDSAFE) What was hidden while editing - pieces, objects, nodes' gizmos - kept for the next session of the same
// level (<scene>.view.txt beside its layout - level_editor_work_rules.h), and put back as the editor starts: hidden state no
// longer goes when the editor closes. Not the layout's: the level plays the same either way.
std::string view_path(uint32_t scene)
{
    return game_folder_path("thug2-decomp-layouts") + "\\" + rules::view_file_name(layout::file_key(scene)); // (its copy's)
}

void keep_view()
{
    const uint32_t scene = scenery::world_scene_key(scenery::main_scene());
    if (scene == 0U) {
        return;
    }
    rules::ViewState state;
    state.sectors = view::hidden_sector_ids(); // (copies too: their checksums are kept from load to load - B9)
    state.objects = view::hidden_object_ids();
    state.gizmos = organize::hidden_gizmos();
    const std::string path = view_path(scene);
    if (rules::view_empty(state)) {
        if (fs::disk().kind(path.c_str()) == fs::PathKind::kFile) {
            fs::disk().remove(path.c_str());
        }
        return;
    }
    fs::disk().make_folder(game_folder_path("thug2-decomp-layouts").c_str());
    std::string why;
    if (!fs::write_whole(path, rules::view_text(state), {}, &why)) {
        get_log("level editor: the hidden view not kept - %s", why.c_str());
    }
}

void bring_back_view()
{
    const uint32_t scene = scenery::world_scene_key(scenery::main_scene());
    std::string text;
    if (scene == 0U || !fs::read_text(view_path(scene), &text)) {
        return;
    }
    rules::ViewState state;
    if (!rules::read_view(text, &state)) {
        get_log("level editor: %s isn't a view file - not read", view_path(scene).c_str());
        return;
    }
    const int hidden = view::conceal(state.sectors, state.objects);
    organize::set_hidden_gizmos(state.gizmos);
    get_log("level editor: the last session's hidden view back - %d hidden, %d gizmos", hidden,
            static_cast<int>(state.gizmos.size()));
}

// The crash logger's hook (platform/run_log.h): what the editor was doing, and its unsaved changes autosaved.
void on_crash()
{
    static int logged = 0;
    if (!editor_session().active_ && !unsaved_changes().unsaved_) {
        return;
    }
    if (logged < 4) {
        ++logged;
        get_log("level editor: %s at the exception; last action: %s", editor_session().active_ ? "running" : "not running",
                editor_session().last_action_.data());
    }
    layout::write_autosave_from_crash();
}

} // namespace
namespace internal {

Mouse& stored_mouse()
{
    static core::NoDestroy<Mouse> mouse;
    return mouse.get();
}

PickedSet& picked_set()
{
    static core::NoDestroy<PickedSet> picked;
    return picked.get();
}

DragSession& drag_session()
{
    static core::NoDestroy<DragSession> drag;
    return drag.get();
}

TransformSession& transform_session()
{
    static core::NoDestroy<TransformSession> transform;
    return transform.get();
}

ToolOptions& tool_options()
{
    static core::NoDestroy<ToolOptions> options;
    return options.get();
}

ClickCycle& click_cycle()
{
    static core::NoDestroy<ClickCycle> cycle;
    return cycle.get();
}

PlacePalette& place_palette()
{
    static core::NoDestroy<PlacePalette> palette;
    return palette.get();
}

Confirmations& confirmations()
{
    static core::NoDestroy<Confirmations> confirm;
    return confirm.get();
}

Browser& stored_browser()
{
    static core::NoDestroy<Browser> browser;
    return browser.get();
}

} // namespace internal
namespace {

void read_window_size(uint32_t window_id)
{
    input::window_size(window_id, &stored_mouse().window_width_, &stored_mouse().window_height_);
}

void handle_event(const input::Event& event)
{
    if (!editor_session().active_) {
        ui::play_event(event); // (playing in the Scene panel: its menus - level_editor_ui_app.h)
        return;
    }
    // (the UI first: over a panel, or while it wants the keys, the event is its own - level_editor_ui.h)
    if (ui::underway() &&
        !ui::route_event(event, drag_session().dragging_ || stored_mouse().right || triggers::resizing())) {
        return;
    }
    switch (event.type) {
    case input::EventType::kMouseMotion:
        stored_mouse().x = static_cast<float>(event.x);
        stored_mouse().y = static_cast<float>(event.y);
        stored_mouse().rel_x_ += static_cast<float>(event.dx);
        stored_mouse().rel_y_ += static_cast<float>(event.dy);
        read_window_size(event.window);
        break;
    case input::EventType::kMouseButtonDown:
    case input::EventType::kMouseButtonUp: {
        const bool down = event.type == input::EventType::kMouseButtonDown;
        if (!drag_session().relative_) {
            stored_mouse().x = static_cast<float>(event.x);
            stored_mouse().y = static_cast<float>(event.y);
        }
        read_window_size(event.window);
        if (event.button == input::kMouseLeft) {
            stored_mouse().left = down;
            ++(down ? stored_mouse().left_presses_ : stored_mouse().left_releases_);
        } else if (event.button == input::kMouseRight) {
            stored_mouse().right = down;
        } else if (event.button == input::kMouseMiddle && down) {
            ++stored_mouse().middle_presses_;
        }
        break;
    }
    case input::EventType::kMouseWheel:
        stored_mouse().wheel += event.wheel_flipped ? -event.wheel : event.wheel;
        break;
    case input::EventType::kKeyDown:
        // While dragging: X / Y / Z, digits, - . and Backspace typed (level_editor_transform.h), Enter applies.
        if (drag_session().dragging_) {
            const auto code = static_cast<SDL_Scancode>(event.key);
            char character = 0;
            if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9) {
                character = static_cast<char>('1' + (code - SDL_SCANCODE_1));
            } else if (code >= SDL_SCANCODE_KP_1 && code <= SDL_SCANCODE_KP_9) {
                character = static_cast<char>('1' + (code - SDL_SCANCODE_KP_1));
            } else if (code == SDL_SCANCODE_0 || code == SDL_SCANCODE_KP_0) {
                character = '0';
            } else if (code == SDL_SCANCODE_MINUS || code == SDL_SCANCODE_KP_MINUS) {
                character = '-';
            } else if (code == SDL_SCANCODE_PERIOD || code == SDL_SCANCODE_KP_PERIOD) {
                character = '.';
            } else if (code == SDL_SCANCODE_BACKSPACE) {
                character = '\b';
            } else if (!event.repeat && code >= SDL_SCANCODE_X && code <= SDL_SCANCODE_Z) {
                character = static_cast<char>('x' + (code - SDL_SCANCODE_X));
            }
            if (code == SDL_SCANCODE_RETURN || code == SDL_SCANCODE_KP_ENTER) {
                transform_session().typed_apply_ = true;
                break;
            }
            if ((character != '\0') && xform::type_key(&transform_session().typed_, character)) {
                break;
            }
        }
        // Escape: first what's open (a drag put back, the browser, the help), then the selection, then leave.
        if (event.key == SDL_SCANCODE_ESCAPE && !event.repeat &&
            !actions::get_capturing() && !rotate_tool::asking()) { // (a question up: its own Escape)
            if (drag_session().dragging_ || browser_has_keys() || tool_options().help_ || place_palette().place_open_ ||
                (confirmations().confirm_hide_ != 0U) || confirmations().confirm_reset_ ||
                chains::get_drawing() != chains::Blit::kNone || chains::wants_pick() ||
                !picked_set().objects_.empty() || scenery::has_selection() || picked_set().node_selected_ ||
                ux8::wants_escape() || // (UX8: a pie, walking)
                ux9::occupied()) {     // (UX9: a tool armed)
                editor_session().cancel_requested_ = true;
            } else if (!shell::on()) {
                // (the editor mode never leaves to the game: File > Exit quits - level_editor_shell.h)
                editor_session().exit_requested_ = true;
            }
        }
        break;
    default:
        break;
    }
}

} // namespace

bool is_switched_on() { return sys::editor_mode::on(); }

bool debug_enabled()
{
    static build_info::LiveInt on{"features", "debug_editor", 0}; // (round CS: read again after the game writes the settings file - build_info::LiveInt)
    return on.on();
}

bool live_now() { return editor_session().active_; }

namespace internal {

OcclusionSwitch& occlusion_switch()
{
    static core::NoDestroy<OcclusionSwitch> state;
    return state.get();
}

} // namespace internal

bool pass_key(bool* released, bool down)
{
    if (!down) {
        *released = true;
        return false;
    }
    return *released;
}

bool pass_pause_key(bool down)
{
    // (the editor mode: the game's Start never leaves the editor - level_editor_shell.h)
    if (shell::on()) {
        editor_session().pause_key_released_ = false;
        return false;
    }
    // (while dragging, browsing, reading the help or with something selected the key closes / deselects that instead - handle_event - and counts again
    // only once it has been up)
    // (drawing a chain: Enter finishes it - level_editor_chains.h)
    if (drag_session().dragging_ || editor_session().cancel_requested_ || browser_has_keys() || tool_options().help_ || have_selection() || picked_set().node_selected_ ||
        chains::get_drawing() != chains::Blit::kNone || chains::wants_pick() || !ui::keys_to_editor()) {
        editor_session().pause_key_released_ = false;
        return false;
    }
    return pass_key(&editor_session().pause_key_released_, down);
}

// (offline only, outside career-type modes: no LEVEL EDITOR in a network session or in story / classic... -
// level_editor_layout.h)
bool cfunc_available(script::Struct* /*params*/, script::Context /*context*/)
{
    // (round EDMAKE3: not while two players play the level - level_editor_shell.h)
    return is_switched_on() && render::current_level() != 0 && !layout::get_refused() &&
           make_rules::editor_players_refusal(layout::current_mode().players) == nullptr;
}

// The actions that work on the selection, refused while nothing is selected (their menu items greyed, their keys
// telling why) - kept by the registry for actions enrolled later too (the modules' on their first frame).
void gate_on_selection()
{
    static constexpr auto kOnSelection = std::to_array<const char*>(
        {"duplicate", "delete", "home", "copy", "copy_props", "select_similar", "select_family", "make_group",
         "drop", "frame_selection", "repeat_duplicate", "modal_transform", "modal_rotate", "linked_duplicate",
         "create_prefab", "select_touching", "select_cluster", "replace_selection", "unlink", "ungroup",
         "turn_left", "turn_right", "scale_up", "scale_down",
         "align_x_min", "align_x_centre", "align_x_max", "align_y_min", "align_y_centre", "align_y_max", "align_z_min",
         "align_z_centre", "align_z_max", "distribute_x", "distribute_y", "distribute_z"});
    for (const char* id : kOnSelection) {
        actions::require(id, [] { return have_selection(); }, "select something first");
    }
    // (Rail on Selected Piece: the top edges of a scenery piece - level_editor_arrange.h)
    actions::require("edge_rail", [] { return scenery::has_selection(); }, "select a scenery piece first");
    // (a rail's / path's point: Insert, End, J, U - level_editor_chains.h)
    for (const char* id : {"chain_insert", "chain_extend", "chain_link", "chain_unlink"}) {
        actions::require(
            id, [] { return picked_set().node_selected_ && chains::is_chain_node(picked_set().node_name_); },
            "select a rail or path point first");
    }
}

bool cfunc_start(script::Struct* /*params*/, script::Context /*context*/)
{
    if (!is_switched_on()) {
        get_log("level editor: only in the editor mode (thug2-editor.exe, -editor)");
        return false;
    }
    if (editor_session().active_) {
        return true;
    }
    // (the pause menu's live pause - game/front_end/live_pause.h - becomes the frozen pause the editor's tools expect)
    if (modules::FrontEnd* front_end = modules::front_end_instance().get(); front_end && front_end->is_live_paused()) {
        front_end->get_pause_game(true);
    }
    // The UI (Dear ImGui): the editor's only face - when it can't start on the game's window or device, the editor
    // doesn't (the reason on screen and in the log; nothing of the level changed yet).
    std::string edited;
    if (!ui::kickoff(&edited)) {
        get_log("level editor: ERROR - not started - the panels: %s", edited.c_str());
        edited = "The editor can't start: " + edited;
        layout::panel_message(edited.c_str());
        open_in_level::note_failure(edited);
        return false;
    }
    // The level becomes its edited copy (its saved layout put in place if it wasn't) - never in a network session or a
    // career-type mode (the player told why on screen: the pause menu stays).
    if (!layout::enter_edited_copy(&edited)) {
        ui::halt();
        get_log("level editor: not started - %s", edited.c_str());
        layout::panel_message(edited.c_str());
        open_in_level::note_failure(edited);
        return false;
    }
    editor_session().active_ = true;
    fly_camera().camera_ = nullptr;
    drawn_view().have_view_ = false;
    editor_session().last_counter_ = 0;
    editor_session().pause_key_released_ = false;
    editor_session().exit_requested_ = false;
    editor_session().cancel_requested_ = false;
    picked_set().hover_ = {};
    picked_set().objects_.clear();
    picked_set().hover_sector_ = 0;
    scenery::get_reset();
    drag_session().dragging_ = false;
    drag_session().axis_ = drag_session().hover_axis_ = -1;
    // (the steps are kept through a play test - Play / Play from Here and back: the same level load, the edits still in
    // place; they hold ids and values, never the play's objects. Another level, or the level loaded again: dropped)
    if (undo_steps().load_ != layout::level_loads()) {
        undo_steps().undo_.clear();
        undo_steps().redo_.clear();
        undo_steps().load_ = layout::level_loads();
    }
    undo_steps().has_pending_ = false;
    undo_steps().drawing_ = false; // (a drawing the last session left unfinished folds nothing of this one's)
    unsaved_changes().moves_ = 0;
    tool_options().help_ = false;
    stored_browser() = Browser{};
    view::kickoff();
    bring_back_view(); // (what was hidden last time, hidden again)
    overlays::kickoff();  // (the view menus: Lit to start with - level_editor_overlays.h)
    ux8::kickoff();       // (no pie, not walking, not following - level_editor_ux8.h)
    ux9::kickoff();       // (UX9: gap wizard, skateability, ground tool - level_editor_ux9.h)
    faces::kickoff();     // (map3: Faces mode off, nothing selected)
    lights::kickoff();    // (round LD3: the Lights mode's action - level_editor_lights.h)
    look::kickoff();      // (round LOOK: the Look panel's action - level_editor_look.h)
    triggers::kickoff();  // (the level's trigger volumes found)
    goal_edit::kickoff(); // (the goals out of play while editing - level_editor_goals.h)
    sets::kickoff();      // (EDSETS: every set there to edit - level_editor_sets.h)
    script_file::kickoff(); // (EDSCRIPT: the script file's regions written again - level_editor_script.h)
    entities::kickoff();
    // (occlusion off while flying the editor's camera: O turns it back on - kept for the next time; the setting from
    // [Graphics] OcclusionCulling comes back when the editor closes)
    occlusion_switch().occlusion_in_play_ = render::occlusion_off();
    // (the camera tools and the preferences - level_editor_camera.h, level_editor_prefs.h)
    fly_camera().speed_ = static_cast<float>(prefs::get_pull().fly_speed_);
    view_cam::kickoff(scenery::world_scene_key(scenery::main_scene()));
    split_view::kickoff(scenery::world_scene_key(scenery::main_scene())); // (the split view - level_editor_split.h)
    play_test::on_editor_start(); // (the trail's run ends; the level's trails file read - level_editor_playtest.h)
    actions::seed_keys(input::keys()); // (the key that opened the editor doesn't act at once)
    gate_on_selection();
    // (two actions on one chord both fire on its press - L locked the selection and opened the Lights mode: said once
    // a run, with the keys as bound now)
    static bool conflicts_logged = false;
    if (!conflicts_logged) {
        conflicts_logged = true;
        const int count = static_cast<int>(actions::get_all().size());
        for (int index = 0; index < count; ++index) {
            for (const int other : actions::conflicts(index)) {
                if (other > index) {
                    get_log("level editor: WARNING - %s and %s share a key (%s): both run on its press",
                            actions::get_pull(index)->id.c_str(), actions::get_pull(other)->id.c_str(),
                            actions::get_keys_text(index).c_str());
                }
            }
        }
    }
    render::occlusion_off() = occlusion_switch().occlusion_off_;
    tool_options().families_ = static_cast<uint32_t>(config_int("editor", "families", static_cast<int>(nodes::kAllFamilies))) &
                 nodes::kAllFamilies;
    tool_options().pick_filter_ =
        static_cast<uint32_t>(config_int("editor", "pick", static_cast<int>(picking::kAll))) & picking::kAll;
    click_cycle().cycle_ = Cycle{};
    click_cycle().hover_cycle_ = -1;
    picked_set().hover_passed_ = 0;
    picked_set().node_selected_ = false;
    picked_set().field_editing_ = false;
    picked_set().hover_node_ = -1;
    drawn_view().pickables_.clear();
    hud::get_reset();
    stored_mouse() = Mouse{};
    editor_session().saved_cursor_ = input::show_cursor(input::kCursorQuery);
    input::set_cursor_follows_device(false); // (its cursor stays shown, whatever device was used last)
    input::show_cursor(input::kCursorShow);
    // (unsaved changes of an earlier level - its autosave was written when the editor was left - aren't this level's)
    if (unsaved_changes().unsaved_load_ != layout::level_loads()) {
        mark_saved(); // (the level as loaded: its saved layout, no history yet)
    }
    unsaved_changes().snapshot_changes_ = unsaved_changes().changes_ - 1; // (a snapshot on the first frame, if unsaved)
    unsaved_changes().last_autosave_ = platform::ticks_ms();
    unsaved_changes().offer_pending_ = unsaved_changes().offer_show_ = layout::autosave_offered();
    note_action("entered the editor");
    get_log("level editor: on");
    hud::get_message(edited.empty() ? "Level Editor - F1: Keyboard Shortcuts" : edited, edited.empty() ? kWelcomeSeconds : kEditedSeconds);
    if (debug_enabled()) {
        object_edit::log_census();
        scenery::log_census();
        // (rail points away from their nodes' pos=: where the node layer shows them - the rail manager's)
        int away = 0;
        for (const nodes::Elem& elem : nodes::get_all()) {
            script::Struct* structure = elem.family == nodes::Family::kRail ? nodes::struct_of(elem) : nullptr;
            script::VectorValue v = {};
            V3 rail{};
            if (!structure || !structure->fetch_vec(kPos, &v, 0) || !scenery::get_rail_point(elem.name, &rail) ||
                (rail.x == v.x && rail.y == v.y && rail.z == v.z)) {
                continue;
            }
            if (++away <= kMaxRailLogs) {
                get_log(
                    "level editor: rail point %s at (%.1f, %.1f, %.1f) - its node's pos= (%.1f, %.1f, %.1f), shown at "
                    "(%.1f, %.1f, %.1f)",
                    nodes::caption(elem.name).c_str(), rail.x, rail.y, rail.z, v.x, v.y, v.z, elem.pos.x, elem.pos.y,
                    elem.pos.z);
            }
        }
        get_log("level editor: %d rail points away from their nodes' pos=", away);
    }
    return true;
}

namespace internal {

// The ground below a point: the game's collision ray (a ProbeRay: constructor 0x00417760; 0x00417710 (start, end,
// movables) casts it - thiscall, RET 0xC, true on a hit; the hit's normal at +0x24, its point at +0x34), static
// collision only, from `from` along `to - from`.
bool get_cast(V3 from, V3 to, V3* hit)
{
    render::ProbeRay ray_storage;
    render::ProbeRay* ray = &ray_storage;
    const maths::Vec4 start = {.x = from.x, .y = from.y, .z = from.z, .w = 1.0F};
    const maths::Vec4 end = {.x = to.x, .y = to.y, .z = to.z, .w = 1.0F};
    if (ray->get_collision_along(&start, &end, false) == 0) {
        return false;
    }
    const auto& point = ray->hit().point;
    *hit = {.x = point[0], .y = point[1], .z = point[2]};
    return true;
}
bool ground_below(V3 from, V3* ground) { return get_cast(from, {.x = from.x, .y = from.y - kGroundProbeDepth, .z = from.z}, ground); }

bool browser_has_keys()
{
    return stored_browser().open && (!content::hosts_this_level() || content::has_focus());
}

bool scene_key(int index) { return actions::squeezed(index) && (actions::commanded(index) || !browser_has_keys()); }

namespace {

constexpr float kAboveFloor = 40.0F;  // the height Stay Above Ground keeps the camera above a floor (units)
constexpr float kFloorNormalY = 0.5F; // a face turned up more than this (within 60 degrees of level) is a floor

// The collision ray's first floor (a face turned up) from `from` to `to`, met from above.
bool floor_along(V3 from, V3 to, V3* hit)
{
    render::ProbeRay ray_storage;
    render::ProbeRay* ray = &ray_storage;
    const maths::Vec4 start = {.x = from.x, .y = from.y, .z = from.z, .w = 1.0F};
    const maths::Vec4 end = {.x = to.x, .y = to.y, .z = to.z, .w = 1.0F};
    if (ray->get_collision_along(&start, &end, false) == 0) {
        return false;
    }
    const auto& normal = ray->hit().normal;
    const V3 face = {.x = normal[0], .y = normal[1], .z = normal[2]};
    if (face.y <= kFloorNormalY || get_dot(to - from, face) >= 0.0F) {
        return false; // (a wall, or the floor's underside: going up through a floor is the way out)
    }
    const auto& point = ray->hit().point;
    *hit = {.x = point[0], .y = point[1], .z = point[2]};
    return true;
}

} // namespace

V3 get_fly_to(V3 from, V3 to)
{
    if (!prefs::get_pull().stay_above_ground_) {
        return to;
    }
    // (the probe reaches kAboveFloor below where the camera goes, so it never comes nearer a floor than that)
    const V3 low = {.x = to.x, .y = to.y - kAboveFloor, .z = to.z};
    V3 floor{};
    if (!floor_along(from, low, &floor)) {
        return to;
    }
    // Slide: the floor under where the camera was going, looked for from above the floor met.
    const float top = std::max(from.y, floor.y + kAboveFloor);
    V3 under{};
    if (floor_along({.x = to.x, .y = top, .z = to.z}, low, &under)) {
        return {.x = to.x, .y = std::max(to.y, under.y + kAboveFloor), .z = to.z};
    }
    return from;
}

} // namespace internal
namespace {

// Leaving the editor: the skater (hidden while editing) put on the ground below the camera, facing the way the camera
// looked, on its board and still - the game's own restart (test_view::jump_to: the custom restart's skating form, its
// momentum gone), so play starts there as from a restart, not rolling on with the speed it had when the editor opened.
void place_skater_below_camera()
{
    // (below the camera; else from high above it - the camera may have gone through the floor)
    V3 ground{};
    const bool found =
        ground_below(fly_camera().pos_, &ground) || ground_below({.x = fly_camera().pos_.x,
                                                                          .y = fly_camera().pos_.y + 3000.0F,
                                                                          .z = fly_camera().pos_.z},
                                                                         &ground);
    if (!found) {
        ground = fly_camera().pos_;
    }
    const TickCycle frame = frame_from_yaw_pitch(fly_camera().yaw_, 0.0F);
    const float heading = (std::abs(frame.back.x) + std::abs(frame.back.z) > kTinyForwardLength)
                              ? std::atan2(-frame.back.x, -frame.back.z) * kDegreesPerHalfTurn / maths::kPi
                              : 0.0F;
    const std::string why = test_view::jump_to({.x = ground.x, .y = ground.y, .z = ground.z}, true, heading, nullptr,
                                               true);
    if (!why.empty()) {
        get_log("level editor: the skater not put down - %s", why.c_str());
        return;
    }
    get_log("level editor: the skater put at (%.0f, %.0f, %.0f) heading %.0f%s", ground.x, ground.y, ground.z,
            static_cast<double>(heading),
            found ? " (the ground below the camera)" : " (the camera's place: no ground found below)");
}

} // namespace

bool cfunc_stop(script::Struct* /*params*/, script::Context /*context*/)
{
    if (!editor_session().active_) {
        return true;
    }
    play_test::on_editor_stop(); // (a simulation stopped, the world put back - level_editor_playtest.h)
    end_drag();
    scenery::finalise(); // (the moved scenery's collision where it now is, before the skater is put down)
    object_edit::keep_records(); // (the objects' edits as left: what a save outside the editor writes - EDSAFE B6)
    // (unsaved changes autosaved - unless an older autosave is still offered)
    if (unsaved_changes().unsaved_ && layout::get_snapshot()) {
        layout::write_autosave();
    }
    note_action("left the editor");
    scenery::end_tints(object_edit::resolve_tint, true);
    preview::conceal();
    split_view::halt(); // (the views' settings kept; before the camera's and the view mode's are dropped)
    keep_view();      // (what is hidden kept for the next session - before it's shown again)
    view::halt();     // (everything hidden in the editor shown again)
    overlays::halt(); // (the view mode back to Lit)
    ux8::halt();
    ux9::halt();
    thumbs::halt(); // (the Add palette's thumbnails freed)
    ruler::set_armed(false);
    faces::halt();
    lights::halt();
    look::halt();
    carry::disarm();
    triggers::halt();
    sets::halt();      // (EDSETS: each set as the level starts it - level_editor_sets.h)
    entities::halt();  // (the previewed object put back)
    render::occlusion_off() = occlusion_switch().occlusion_in_play_;
    view_cam::halt();
    ui::halt();
    set_relative(false);
    place_skater_below_camera();
    if (fly_camera().camera_) {
        fly_camera().camera_->set_at_point(fly_camera().saved_pos_);
        fly_camera().camera_->set_basis_frame(fly_camera().saved_matrix_);
    }
    input::set_cursor_follows_device(true);
    if (editor_session().saved_cursor_ >= 0) {
        input::show_cursor(editor_session().saved_cursor_);
    }
    editor_session().active_ = false;
    // (the goals put in play again, with their changes - once the editor is off: put_in_play refuses while it's live)
    goal_edit::halt();
    script_file::halt(); // (EDSCRIPT: the blocks' setup run again on the objects as they now are)
    fly_camera().camera_ = nullptr;
    picked_set().hover_ = {};
    picked_set().objects_.clear();
    picked_set().hover_sector_ = 0;
    scenery::clear_selection();
    get_log("level editor: off (%d changes, %d scenery pieces moved since the level loaded%s)", unsaved_changes().moves_,
            scenery::get_moved_count(), unsaved_changes().unsaved_ ? "; not saved" : "");
    return true;
}

namespace {

// LevelEditor_EditorMode: the editor mode is on (the overlay's pause menu leaves out what would leave the level -
// level_editor_shell.h).
bool cfunc_editor_mode(script::Struct* /*params*/, script::Context /*context*/) { return shell::on(); }

} // namespace

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "LevelEditor_Available", .function = &cfunc_available},
        {.name = "LevelEditor_Start", .function = &cfunc_start},
        {.name = "LevelEditor_Stop", .function = &cfunc_stop},
        {.name = "LevelEditor_PickLevel", .function = &layout::cfunc_pick_level},
        {.name = "LevelEditor_EditedLevels", .function = &layout::cfunc_edited_levels},
        {.name = "LevelEditor_PlayCamera", .function = &cameras::cfunc_play_camera}, // (map4)
        {.name = "LevelEditor_EditorMode", .function = &cfunc_editor_mode},
    });
    script::install_script_functions(kFunctions);
}

void prepare_all()
{
    lang::load();         // (the editor's text in the player's language, before the actions are made - level_editor_lang.h)
    log_panel::prepare(); // (the Log window's lines kept from now on - level_editor_log_panel.h)
    input::add_event_handler(handle_event);
    set_crash_hook(on_crash);
    // (node names for the HUD: Fire_Tender rather than 61EF3AD4 - kept in the game too, as when it offered the editor:
    // the log's and the loading console's names)
    script::keep_qb_names(true);
    ux3::prepare_all(); // (the Outliner's records in the layouts, the actions' callbacks - level_editor_ux3.h)
    ux8::
        prepare_all(); // (pies, quick sets, walk / follow / teleport, controller mode: their actions - level_editor_ux8.h)
    sets::prepare_all(); // (EDSETS: the sets' layout records - level_editor_sets.h)
    surfaces::prepare_all(); // (EDCONTENT: face terrain and mesh surface records - level_editor_surfaces.h)
    library::prepare_all();  // (EDCONTENT: new things' records - level_editor_library.h)
    script_file::prepare_all(); // (EDSCRIPT: the blocks' layout records - level_editor_script.h)
    organize::prepare_layers(); // (EDSETS2: Parent to Active / Clear Parent - level_editor_organize.h)
    ux9::prepare_all(); // (UX9: its actions and the ground pieces' layout records - level_editor_ux9.h)
    content::prepare_all(); // (the Content Browser's keys, the prop packs' layout records - level_editor_content.h)
    rotate_tool::prepare_all(); // (Home, Revert, V, Alt+R and the rotation hints - level_editor_rotate.h)
    scenery::prepare_units(); // (Select Touching / Cluster, Ungroup, Pick Groups / Pieces - level_editor_scenery.h)
    split_view::prepare_all(); // (Maximise View, the layouts - level_editor_split.h)
}

void input_logic()
{
    if (!editor_session().active_) {
        return;
    }
    // Play from here (F5, Ctrl+P - level_editor_play.h): the editor's camera and selection kept for the way back, then
    // left as Escape leaves it (Play closes the pause menu that brings back).
    if (perform::take_request()) {
        perform::get_keep(resume_now(), layout::level_loads());
        play_test::note_play_start(); // (the world as the editor leaves it, put back on the way back - EDSAFE B6)
        editor_session().exit_requested_ = true;
        get_log("level editor: play from here");
    }
    // (the editor mode's File > Open Level: closed, then the other level loads - level_editor_shell.h)
    if (shell::take_leave_request()) {
        editor_session().exit_requested_ = true;
        get_log("level editor: closing for another level");
    }
    if (!editor_session().exit_requested_) {
        return;
    }
    editor_session().exit_requested_ = false;
    if (debug_enabled()) {
        get_log("level editor: Escape - running level_editor_exit");
    }
    script::launch_script("level_editor_exit", nullptr, nullptr, false);
}

void place_camera(gfx::ViewCam* camera)
{
    if (!editor_session().active_ || !camera) {
        return;
    }
    if (!fly_camera().camera_) {
        fly_camera().camera_ = camera;
        fly_camera().saved_pos_ = camera->at_point();
        fly_camera().saved_matrix_ = camera->basis_frame();
        fly_camera().pos_ = {.x = camera->at_point().x, .y = camera->at_point().y, .z = camera->at_point().z};
        const maths::Vec4& back = core::at(camera->basis_frame().row, 2);
        yaw_pitch_from_back({.x = back.x, .y = back.y, .z = back.z}, {.yaw = &fly_camera().yaw_, .pitch = &fly_camera().pitch_});
        if (debug_enabled()) {
            get_log("level editor: camera %p at (%.1f, %.1f, %.1f), yaw %.1f, pitch %.1f degrees",
                    static_cast<void*>(camera), fly_camera().pos_.x, fly_camera().pos_.y, fly_camera().pos_.z, fly_camera().yaw_ * kDegreesPerHalfTurn / maths::kPi,
                    fly_camera().pitch_ * kDegreesPerHalfTurn / maths::kPi);
        }
        // (back from play from here: the camera and the selection as they were - level_editor_play.h)
        perform::Resume resume;
        if (perform::take_resume(&resume, layout::level_loads())) {
            apply_resume(resume);
        }
    }
    if (camera != fly_camera().camera_) {
        return;
    }
    TickCycle frame = fly_camera().frame();
    V3 pos = fly_camera().pos_;
    split_view::pass_pose(&pos, &frame); // (another view's pass: its camera - level_editor_split.h)
    camera->set_at_point({.x = pos.x, .y = pos.y, .z = pos.z, .w = 1.0F});
    core::at(camera->basis_frame().row, 0) = {.x = frame.right.x, .y = frame.right.y, .z = frame.right.z, .w = 0.0F};
    core::at(camera->basis_frame().row, 1) = {.x = frame.up.x, .y = frame.up.y, .z = frame.up.z, .w = 0.0F};
    core::at(camera->basis_frame().row, 2) = {.x = frame.back.x, .y = frame.back.y, .z = frame.back.z, .w = 0.0F};
}

float adjust_view_angle(gfx::ViewCam* camera, float angle)
{
    return editor_session().active_ && camera && camera == fly_camera().camera_ ? split_view::pass_view_angle(angle) : angle;
}

float get_near_plane(gfx::ViewCam* camera, float near_z)
{
    return editor_session().active_ && camera && camera == fly_camera().camera_ ? split_view::pass_near_plane() : near_z;
}

void note_view(gfx::ViewCam* camera, float angle, float aspect, std::span<const uint32_t, 4> viewport)
{
    if (!editor_session().active_ || camera != fly_camera().camera_) {
        return;
    }
    const Lens lens = lens_for({.angle_degrees_ = angle, .aspect = aspect});
    // (the frame drawn into the Scene panel's picture: the view where the picture is in the window's back buffer, so
    // the editor's projections, the mouse and the overlay stay in the window's pixels - level_editor_ui_app.h)
    std::array<uint32_t, 4> rect = {core::at(viewport, 0), core::at(viewport, 1), core::at(viewport, 2), core::at(viewport, 3)};
    if (ui::app::PictureOrigin origin; ui::app::picture_origin(&origin)) {
        core::at(rect, 0) += static_cast<uint32_t>(std::lround(origin.x));
        core::at(rect, 1) += static_cast<uint32_t>(std::lround(origin.y));
    }
    if (split_view::note_pass(lens, rect)) {
        return; // (another view's pass: noted as that view's - level_editor_split.h)
    }
    if (debug_enabled() && !drawn_view().have_view_) {
        get_log("level editor: view %u,%u %ux%u, angle %.2f, aspect %.4f", core::at(rect, 0), core::at(rect, 1), core::at(rect, 2),
                core::at(rect, 3), angle, aspect);
    }
    drawn_view().lens_ = lens;
    std::ranges::copy(rect, drawn_view().viewport_.begin());
    drawn_view().have_view_ = true;
}

void tick_frame()
{
    tick_level_systems();
    if (!editor_session().active_) {
        return;
    }
    tick_hud_and_autosave();
    // (a node selected that no longer exists - an undo, a layout put back, a reset took it away - is no selection: the
    // panels and the commands then agree; have_selection never counted it)
    if (picked_set().node_selected_ && nodes::get_find(picked_set().node_name_) < 0) {
        picked_set().node_selected_ = false;
    }
    EditorFrame editor_frame;
    editor_frame.seconds = take_frame_seconds();
    editor_frame.input = take_mouse();
    if (!fly_camera().camera_) {
        return;
    }
    // (the split view: the view under the mouse is the one the editor works in; an ortho one's right drag pans it -
    // level_editor_split.h)
    split_view::tick_frame();
    split_view::pan_ortho(&editor_frame.input.rel_x_, &editor_frame.input.rel_y_, editor_frame.input.right);
    read_keys_and_pad(editor_frame);
    if (global_keys_and_walk(editor_frame)) {
        return;
    }
    handle_escape();
    editor_frame.no_change_ = drag_session().dragging_ || fly_camera().key_moving_ ||
                              picked_set().field_editing_ || triggers::resizing();
    tick_panels(editor_frame);
    edit_keys(editor_frame);
    view_keys();
    split_view::tick_keys();
    tick_triggers_and_tools(editor_frame);
    command_keys(editor_frame);
    finish_chain_drawing(editor_frame.input);
    look_and_fly(editor_frame);
    cast_mouse_ray(editor_frame);
    apply_ray_tools(editor_frame);
    browser_keys(editor_frame);
    move_with_keys(editor_frame);
    log_mouse_debug(editor_frame);
    update_tool_hovers(editor_frame);
    update_drag(editor_frame);
    update_hover(editor_frame);
    handle_clicks(editor_frame);
    finish_frame(editor_frame);
    edit::note_drawing(chains::get_drawing() != chains::Blit::kNone); // (a drawn chain: one undo step - level_editor_modules.h)
}

void blit()
{
    if (!editor_session().active_) {
        // (play from here: the game in the Scene panel while it plays - level_editor_ui_app.h)
        // (round EDMAKE3: Play > Two Players plays there too - level_editor_shell.h)
        const bool playing = render::device().device_made() &&
                             (perform::playing(layout::level_loads()) || shell::two_players_up());
        // (the editor mode: its Start page, or a level opening - level_editor_shell.h)
        if (!playing && render::device().device_made() && shell::draw_frame()) {
            return;
        }
        ui::play_frame(playing);
        return;
    }
    if (!drawn_view().have_view_ || !render::device().device_made()) {
        return;
    }
    const TickCycle frame = fly_camera().frame();
    static std::vector<LineVertex> lines;
    lines.clear();
    const std::vector<objects::GameEntity*> objects = selected_objects();
    add_view_lines(frame, objects, &lines);
    // The UI: the lines through ImGui's draw list, with the panels (level_editor_ui.h).
    if (ui::underway()) {
        draw_with_ui(frame, objects, lines);
        return;
    }
    // The old HUD: the lines on the device (the renderer's cached state).
    if (lines.empty()) {
        return;
    }
    render::device().draw_screen_lines(lines);
}

namespace internal {

void add_view_lines(const TickCycle& frame, const std::vector<objects::GameEntity*>& objects,
                    std::vector<LineVertex>* out)
{
    std::vector<LineVertex>& lines = *out;
    // What's hovered and selected shows outlined, or tinted (update_highlights); boxes only for what couldn't be
    // (yellow hovered, cyan selected); the selection's grind rails, the ground marker and the move arrows as lines.
    objects::GameEntity* hover = drag_session().dragging_ ? nullptr : get_live(picked_set().hover_);
    add_hover_boxes(frame, hover, lines);
    add_selected_boxes(frame, objects, lines);
    if (objects.empty()) {
        for (const auto& segment : scenery::selected_rails()) {
            add_line(segment.first, segment.second, frame, kSegmentColour, &lines);
        }
    }
    // The ground marker: a line from the selection's base down (or up) to the ground below it, and a cross there.
    if (picked_set().have_mark_ && have_selection()) {
        constexpr uint32_t kMark = 0xFFFFE070;
        if (std::fabs(picked_set().mark_base_.y - picked_set().mark_ground_.y) > 1.0F) {
            add_line(picked_set().mark_base_, picked_set().mark_ground_, frame, kMark, &lines);
        }
        const float size = std::max(10.0F, std::min(60.0F, fly_camera().orbit_distance_ * 0.05F));
        add_line(picked_set().mark_ground_ - V3{.x = size, .y = 0.0F, .z = 0.0F},
                 picked_set().mark_ground_ + V3{.x = size, .y = 0.0F, .z = 0.0F}, frame, kMark, &lines);
        add_line(picked_set().mark_ground_ - V3{.x = 0.0F, .y = 0.0F, .z = size},
                 picked_set().mark_ground_ + V3{.x = 0.0F, .y = 0.0F, .z = size}, frame, kMark, &lines);
    }
    // The gizmo (level_editor_transform.h): Move's arrows, Rotate's ring, Scale's cubes - while dragging with one, that
    // one only (a modal Rotate / Scale: the whole gizmo).
    add_gizmo_lines(frame, lines);
}

} // namespace internal

std::vector<std::pair<std::string, std::string>> describe_for_screenshot()
{
    std::vector<std::pair<std::string, std::string>> out;
    if (!editor_session().active_) {
        return out;
    }
    const ui::ShapeMesh model = assemble_model();
    std::array<char, kStatusTextSize> text{};
    out.emplace_back("mode", model.mode ? model.mode : "");
    out.emplace_back("level", model.level);
    text::format_to(text, "(%.1f, %.1f, %.1f)", fly_camera().pos_.x, fly_camera().pos_.y, fly_camera().pos_.z);
    out.emplace_back("camera", text.data());
    text::format_to(text, "yaw %.1f, pitch %.1f degrees", fly_camera().yaw_ * kDegreesPerHalfTurn / maths::kPi, fly_camera().pitch_ * kDegreesPerHalfTurn / maths::kPi);
    out.emplace_back("camera turn", text.data());
    out.emplace_back("selected", model.selected);
    // The view options (level_editor_view.h).
    text::format_to(text, "collision %s (%d faces, %d pieces, %d invisible walls%s), %d hidden in the editor",
                    model.view.collision ? "shown" : "off", model.view.triangles, model.view.sectors, model.view.walls,
                    model.view.capped ? ", capped" : "", model.view.hidden);
    out.emplace_back("view", text.data());
    out.emplace_back("triggers", std::string(triggers::get_shown() ? "shown: " : "hidden: ") + triggers::describe());
    out.emplace_back("goals", goal_edit::describe());
    if (model.view.wall != 0U) {
        out.emplace_back("invisible wall", model.view.wall_name_ + ": " + model.view.wall_info_);
    }
    const ui::ShapeMesh::Selection& sel = model.selection;
    if (!sel.kind.empty()) {
        text::format_to(text, "%s %s at (%.1f, %.1f, %.1f)", sel.kind.c_str(), sel.name.c_str(), sel.pos.x, sel.pos.y,
                        sel.pos.z);
        out.emplace_back("selection", text.data());
    }
    if (model.nodes.selected >= 0 && std::cmp_less(model.nodes.selected, nodes::get_all().size())) {
        const nodes::Elem& node = core::at(nodes::get_all(), model.nodes.selected);
        text::format_to(text, "%s (%s, %s) at (%.1f, %.1f, %.1f)%s%s", nodes::caption(node.name).c_str(),
                        nodes::caption(node.cls).c_str(), nodes::family_name(node.family), node.pos.x, node.pos.y,
                        node.pos.z, node.added ? ", added" : "", node.hidden ? ", hidden" : "");
        out.emplace_back("inspected node", text.data());
    }
    out.emplace_back("under the cursor", model.hover);
    // (the view menus - level_editor_overlays.h: the view mode, the overlays' bits, the arcs, the ruler, the rail shown)
    text::format_to(text, "%s, overlays 0x%03X", overlays::view_mode_name(overlays::view_mode()), overlays::at_hand());
    out.emplace_back("view mode", text.data());
    for (const std::string& line : {arcs::describe(), ruler::describe(), grind_preview::describe()}) {
        if (!line.empty()) {
            out.emplace_back("measure", line);
        }
    }
    if (const std::string ux9 = ux9::describe(); !ux9.empty()) {
        out.emplace_back("ux9", ux9);
    }
    text::format_to(text, "%d changes, %d pieces moved%s", model.changes, model.moved,
                    model.unsaved ? ", unsaved" : "");
    out.emplace_back("changes", text.data());
    // (UX5) the problem checker's last count (the level's own and ignored ones left out) and the notes
    {
        int errors = 0;
        int warnings = 0;
        int infos = 0;
        checks::shown_counts(&errors, &warnings, &infos);
        text::format_to(text, "%d errors, %d warnings, %d notes; %u layout records unresolved; %u note pins", errors,
                        warnings, infos, static_cast<unsigned>(checks::layout_issues().size()),
                        static_cast<unsigned>(notes::get_all().size()));
        out.emplace_back("problems", text.data());
    }
    if (!model.message.empty()) {
        out.emplace_back("message", model.message);
    }
    return out;
}

} // namespace frontend::level_editor
