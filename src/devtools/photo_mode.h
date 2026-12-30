#pragma once

#include <string>

namespace ext {
class Extension;
}

// NOT ORIGINAL - photo mode (ours, added at the user's request: "a mode that can let me fly, and pan the camera, etc,
// with no UI elements or the skater"): the game stops where it is and a free camera flies through the level, the
// picture clean - no HUD, no menus, no panels, no skater.
//
//   On / off: F2 ([Keybinds] PhotoMode= - an SDL key name or scan code), the pause menu's PHOTO MODE (the data overlay's
//   pause menu: tools/pipeline/menu_level/photo_menu.ts) or the console's `photo on | off`; Esc or a pad's B / Start
//   also leave it. In a level only - not in a network game, under the level editor or in the demo viewer.
//   Flying (devtools/free_camera.h - the demo viewer's free camera, smoothed): W / S / A / D, E / Q up / down, the mouse
//   looks (no button needed), the wheel the speed, Shift fast, Ctrl slow; a pad's left stick moves, the right stick
//   looks, the triggers go up (right) and down (left), the shoulders fast (right) and slow (left). The camera starts
//   where the game's is.
//   (round LD3) L: the Lights mode (engine/gfx/lights_mode.h, render_pc/lights_mode.h) - the level's lights outlined,
//   pointed at and edited with the mouse (the cursor shown; the camera looks while the right button is held), its
//   panel and marks left out of screenshots; L again or leaving photo mode closes it.
//   (round LOOK) F5 ([Keybinds] LookPanel=): the Look panel (engine/gfx/look_panel.h) - every visual setting, seen as it is
//   moved; the mouse as with the Lights mode, one of the two at a time.
//
// The game while it is on: held - the main loop runs no logic frame (no clock, no task, no input read for the game) and
// draws render-only frames (engine/ext/extension.h LoopPace::render_only: none of the renderer's own steps, the random
// sequences kept), as the demo viewer's pause and a level's loading screen hold it. Nothing of the simulation runs or
// changes, so leaving photo mode carries on from the very frame it stopped at - physics bit for bit as if photo mode had
// never been on (a pause the game never saw). The world stands still in the pictures (the free camera looks round a
// frozen moment, as a modern game's photo mode does); the sound carries on. Entered from the pause menu, it goes back to
// it.
//
// The picture: the free camera is put on the game's camera for the frame's drawing only and the game's put back once
// the frame is drawn (as the demo viewer's cameras); the 2D pass and every extension's drawing over the frame are left
// out (ext hides_overlays); the local skaters' models - the skater, the board, its shadow caster - are veiled
// (engine/gfx/view_veil.h: left out of the raster passes, the shadow textures and the ray-traced scene - no reflection,
// shadow or bounce of them), the models themselves untouched. The renderer's history sees a camera move and the
// skater's pixels disoccluded, nothing more.
//
// The screenshot key works as everywhere (its notice left out in photo mode); the sidecar has a "photo mode" section:
// on / off and the free camera's position and angles.
namespace devtools::photo_mode {

bool is_on();
// On or off: "" if done, else why not.
std::string set_on(bool on);
// (round LD3) The Lights mode opened in photo mode (L) or closed: "" if done, else why not.
std::string set_lights_mode(bool on);
// (round LOOK) The Look panel opened in photo mode (its key, F5) or closed: "" if done, else why not.
std::string set_look_panel(bool on);
// The console's `photo ...`: on | off | at <x> <y> <z> <yaw> <pitch> | status.
std::string console_command(const std::string& args);

ext::Extension& extension();

} // namespace devtools::photo_mode
