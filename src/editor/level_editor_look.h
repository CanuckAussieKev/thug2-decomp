#pragma once

// NOT ORIGINAL - (round LOOK) the level editor's way to the Look panel (engine/gfx/look_panel.h - the one implementation,
// render_pc/look_panel.h): View > Look opens it in the editor's window, the edits seen in the Scene panel.
namespace frontend::level_editor::look {

// The editor starting / stopping: the action registered (View > Look), the panel closed.
void kickoff();
void halt();
// (the editor's UI frame, after the Scene panel) The panel's window.
void pane(float scale);

} // namespace frontend::level_editor::look
