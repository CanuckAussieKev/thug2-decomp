#pragma once

#include <array>

// NOT ORIGINAL - (round LD3) the level editor's Lights mode: View > Lights or Shift+L opens the Lights mode
// (engine/gfx/lights_mode.h - the one implementation, render_pc/lights_mode.h, photo mode's too) in the editor: every
// light of the level's light file outlined over the Scene panel, what the pointer is on shown in the LIGHTS panel, a click
// in the Scene panel selecting a surface (not the editor's selection - clicks are the mode's while it is on), the panel's
// edits lighting the level at once; a light picked in its list sends the camera there. Esc or L again closes it.
namespace frontend::level_editor::lights {

// The editor starting / stopping: the action registered (View > Lights, L), the mode closed.
void kickoff();
void halt();
// The mode opened (the Look panel's LAMPS button - level_editor_look.h).
void open();
// Whether the mode is open in the editor (its clicks: not the editor's).
bool takes_clicks();
// (the Scene panel's) The marks over the view - `view` its place in ImGui's pixels: x, y, width, height.
void draw_marks(void* list, const std::array<float, 4>& view);
// (the editor's UI frame, after the Scene panel) The pointer, the panel, the camera jump.
void pane(const std::array<float, 4>& view, bool hovered, float scale);

} // namespace frontend::level_editor::lights
