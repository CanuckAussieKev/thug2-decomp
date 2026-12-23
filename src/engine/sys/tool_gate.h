#pragma once

namespace script {
class Context;
class Struct;
} // namespace script

// NOT ORIGINAL (round CAREERMENU) - the one gate for our tools in a career mode. A career - THUG2's story or classic, a
// ported career (THPS3's, THPS4's, THUG1's once it is ported) - is played as the game it comes from: no tools. Free skate,
// single session, the create modes and network games keep them.
//
// What it closes, everywhere by this gate:
//   - the pause menu's tool items (the data overlay's gamemenu_pause.qb, tools/pipeline/menu_level/make_menu_level.ts
//     addLevelEditor: one `if Tools_Allowed` block holding DEMOS / STOP RECORDING, PHOTO MODE, RIDE BMX and DEBUG
//     OPTIONS - the last even with [features] debug_mode=1), mid-run and at a run's end (classic's end of run is the
//     same menu);
//   - debug mode's answer to the scripts (sys/debug_mode.h): CD true / NotCD false in a career mode, so a career's own
//     scripts (THUG1's pause menu gates GOTO RESTART / DEBUG MENU / TEST MENU on `if ! CD`) build their disc build's menus;
//   - the tools' keys: F6 demos (devtools/demo.h), F2 photo mode (devtools/photo_mode.h), F8 the restart tester
//     (devtools/restart_tester.h), the debug viewer's F9 free camera / F10 / F11 / F12 / Home and the controller's Select
//     combos (sys/debug_mode.h, sys/model_viewer.h), the console's ` key (devtools/console.h) - each asks key_allowed;
//     F7 and every other part of THAW's BMX (its bikes, RIDE BMX) ask this gate too (game/rider/thaw_bmx.h allowed).
// Not tools (kept): F4 clips and Print Screen screenshots (capture), F3 the FPS counter (a readout).
// The level editor is not offered outside its editor mode and refuses every mode but free skate / single session itself
// (editor/level_editor_layout.h).
//
// The career test is the game's (goals::in_career_mode, game/skate/game_mode.h), asked through the system hooks
// (game_hooks.h): the engine doesn't know the game's modes.
// (round TWIN5) A twin session (devtools/twin.h) plays its source game next to the source's own exe, which has none of
// our tools: while it runs the gate is held shut in every mode (hold_shut) - debug mode's CD answers the disc build's,
// the viewer isn't launched, THAW's BMX makes no bike - so both games run the same scripts on the same world.
namespace sys::tool_gate {

// Our tools may be used now: not a career mode and the gate not held shut (true before the game is up).
[[nodiscard]] bool tools_allowed();
// (round TWIN5) Held shut (true) or let go (false) - the twin's, for its session.
void hold_shut(bool shut);
// A tool's key was pressed (`tool`: its name in the log): true when the tool may act on it; in a career mode false, and
// logged once per tool (again after the tools have been allowed since).
[[nodiscard]] bool key_allowed(const char* tool);
// Tools_Allowed - condition: our tools may be used in this game mode (the pause menu's tool items).
bool cfunc_tools_allowed(script::Struct* params, script::Context context);
// Our script commands (Tools_Allowed), registered after the game's own table.
void register_script_functions();

} // namespace sys::tool_gate
