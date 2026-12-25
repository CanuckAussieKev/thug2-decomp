#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "editor/level_editor.h"
#include "engine/pad_input/input_source.h"

namespace modules {
struct FrontEnd;
}

// NOT ORIGINAL - play from here (ours; see level_editor.h), after Unreal's Play-In-Editor and Unity's Play button:
//   - In the editor, the play key (Play from Here's keys in the keymap: F5 or Ctrl+P unless rebound) closes it straight into play: the skater is put on the ground below the camera,
//     facing the camera's heading (as leaving always did: LevelEditor_Stop), then the pause menu that leaving brings
//     back is closed too (exit_pause_menu, the pause menu's CONTINUE) - the game runs at once.
//   - In play, Esc, the play key or the Play menu's Stop Playing opens the editor again - one way for all three: the
//     game paused without its menu and the pause menu's LEVEL EDITOR (level_editor_enter) run at once, as the -edit
//     start does (start_level.h). If it can't (paused in a menu, not offered here) it says so on screen. If the editor
//     was left by play from here in the same level load, it comes back with the camera exactly where it was and the
//     selection it had.
//   - The editor's own guards hold: never in a network session or a career-type mode (LevelEditor_Available /
//     Layout::Refused) - the key says so there; not while paused in a menu (the pause menu's LEVEL EDITOR is there).
// The play key in play is the editor's only key outside it; outside the editor mode it is off with the editor.
namespace frontend::level_editor::perform {

constexpr float kDefaultWalkSpeed = 800.0F;

// What the editor was showing when play from here left it (the editor fills it in: level_editor.cpp).
struct Resume {
    V3 pos = {};
    float yaw = 0.0F, pitch = 0.0F;
    float speed = kDefaultWalkSpeed;
    std::vector<uint32_t> objects; // the selected objects' ids
    std::vector<uint32_t> sectors; // the selected scenery
    uint32_t node = 0;             // a node selected by itself (its name; 0: none)
};

// The play key's press, in the editor: asks for play from here.
void get_request();
// The editor's input logic (input_logic, while it runs): a request taken - true once, then `resume` is kept (with the
// level load it belongs to) and the editor runs level_editor_exit.
bool take_request();
void get_keep(const Resume& resume, int level_load);
// The editor starting, once its camera is known: the state to put back - true only after play from here in the same
// level load, and only once.
bool take_resume(Resume* resume, int level_load);

// Once a frame from the front end's input logic while the editor isn't running (its extension): the pause menu
// closed after leaving, the play key in play.
void tick_frame(modules::FrontEnd* front_end);
// Whether the game plays from here now: the editor was left by play from here in this level load (and the way back
// is kept), the editor isn't running, the level and its skater are up - the editor's window shows the game in its
// Scene panel meanwhile (level_editor_ui_app.h).
bool playing(int level_load);
// Whether the keyboard's Pause key (`scancode`, as bound) is kept from the game: Esc while playing from here - the
// editor reads it (tick_frame) and goes back without the pause menu (ext::Extension::takes_pause_key).
bool takes_pause_key(int scancode);
// The way back asked for from the window's Play menu: as the play key in play (the next tick_frame).
void ask_return();

// What the key does in play (pure): the play key pressed, and whether it's allowed (in a level, the skater there, not
// paused, the editor offered here).
enum class Step : uint8_t { kNone, kPauseThenEnter };
Step on_key(bool pressed, bool in_level, bool paused, bool offered);
// Whether the play key is down: Play from Here's keys in the keymap (level_editor_actions.h - F5, Ctrl+P by default).
bool get_key_down(input::KeyState keys);
// The keys that stop playing, as text for the screen: "Esc or F5 / Ctrl+P" (the keymap's, as rebound).
std::string stop_keys_text();

// (round EDMAKE3) Play > Skater: the skaters the game's skater select offers (make_rules::skater_offered), the one
// chosen marked; choose_skater runs the pause menu's choice in the level (load_pro_skater) - refused (why in `why`)
// when skater_refusal says so. The editor's camera, selection and edits are kept.
struct SkaterChoice {
    uint32_t name = 0;
    std::string title;
    bool current = false;
};
std::vector<SkaterChoice> skater_choices();
const char* skater_refusal();
bool choose_skater(uint32_t name, std::string* why);

} // namespace frontend::level_editor::perform
