#pragma once

#include <string>

namespace ext {
class Extension;
}

// NOT ORIGINAL (round MENUCAM) - fly round the main menu's scene and keep the camera there (the user, 2026-12-17: "press
// a key to fly around the mainmenu map, and find a position I like, then press again to save it there").
//
//   Insert ([Keybinds] MenuCamera= - an SDL key name or scan code), on the main menu of the home front end (the game's
//   main menu up and taking the pad - frontend::automation::main_menu_up -, the level loaded the one whose camera the main menu's is - game/front_end/
//   menu_camera.h - so never in a career's own front end or a level; not in a network game. Not behind sys::tool_gate: the
//   main menu's game mode is the career's, and the main menu is where it works): the menus hidden, a free camera from
//   where the menu's is. The scene goes on - the shop's pros keep skating.
//   Flying: the free camera of photo mode and the demo viewer (devtools/free_camera.h) with photo mode's controls - W / S
//   / A / D, E / Q up / down, the mouse looks, the wheel the speed, Shift fast, Ctrl slow; a pad's left stick moves, the
//   right stick looks, the triggers up and down, the shoulders fast and slow.
//   Insert again (a pad's Start or A): saved - [frontend] menu_camera= in thug2-decomp.ini (menu_camera.h) - and the menus
//   back with the camera there. Esc (a pad's B): left without saving, the camera as it was.
//   The console's `menucam` (devtools/console.h): on | save | cancel | at <x> <y> <z> <yaw> <pitch> | clear | status
//   (clear: menu_camera= emptied - THPS4's own SS_MenuCam again).
//
// While flying: every input event is the flight's (input::capture_events - the menus see none), the game reads no key or
// pad (blocks_game_input), the picture is clean (hides_overlays: no menus, no 2D); the free camera is put on the game's
// camera for each frame's drawing and the game's put back once it is drawn (as photo mode's). The game itself runs on.
// The field of view saved is the menu camera's as drawn when the flight began.
namespace devtools::menu_camera_flight {

bool flying();
// On (fly), off saving or off cancelling: "" if done, else why not.
std::string start();
std::string finish(bool keep);
std::string console_command(const std::string& args);

ext::Extension& extension();

} // namespace devtools::menu_camera_flight
