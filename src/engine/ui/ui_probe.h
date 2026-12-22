#pragma once

#include <cstdint>
#include <span>
#include <string>

#include "engine/pad_input/input_source.h"

struct ImGuiContext;

// NOT ORIGINAL - the UI probe (ours, for the test-automation channel - devtools/automation.h): what our Dear ImGui UI
// layers drew last frame, and a mouse and keyboard of its own, so a test can find a button by its label and click it
// without the real mouse (the user's) or the window's focus. Only while the channel is on ([features] automation=1:
// the workspaces); otherwise nothing here runs and the UI reads only the real devices.
//   - What was drawn: Dear ImGui's test-engine hooks (IMGUI_ENABLE_TEST_ENGINE, the imgui target) note every item of
//     a frame - its window, rectangle, label and state (checked, disabled, opened) - for each context separately.
//   - The virtual devices: a position, buttons, keys held, wheel steps and typed text, given to every context at its
//     frame's start (new_frame) as input events, and to the game's input source (engine/pad_input/sdl_input.cpp)
//     instead of the real mouse, with its keys added to the real keyboard's - the level editor's scene view and its
//     shortcuts read those.
//   - A queue of timed steps (a click is: move, wait, down, wait, up), a step at least kStepMs apart and a frame of
//     each context between.
// The console's `ui ...` commands drive it (devtools/console.cpp; the channel's `console ui ...`).
namespace frontend::ui_probe {

// Turned on by the automation channel at start-up (only then are the hooks on and the devices read).
void enable();
bool on();

// A context's frame starting (frontend::ui_backend::new_frame, after the backends'): its items of the last frame kept,
// the hooks turned on for it, the virtual devices' changes given to it as events, the queue moved on.
void begin_frame(ImGuiContext* context);

// For the game's input source: the virtual mouse when it's in use (true: `out` filled), and the keyboard with the
// virtual keys added (`real` unchanged when none is held).
bool mouse(input::MouseState* out);
input::KeyState keys(input::KeyState real);

// A `ui ...` command's answer (`ui help` lists them).
std::string command(const std::string& line);

} // namespace frontend::ui_probe
