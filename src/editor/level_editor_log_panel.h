#pragma once

#include <string>

namespace frontend::level_editor::ux3 {
struct Fonts;
}

// NOT ORIGINAL - the level editor's Log window and its error dialogs (ours; round EDUI, the audit's F6: "the log says
// why" was the only answer the editor gave).
//   - The Log window (Window > Log, the command search's "Log"): the lines the game logs (thug2-decomp.log's, as they
//     are written: the last 2000 kept from the editor mode's start), a search, Errors / Warnings only, the editor's own
//     lines only, Copy and Clear. Errors red, warnings amber.
//   - Error dialogs: what the player must know failed - a save, the saved layout that wouldn't read, an import, the
//     editor that didn't start - with the reason in words, in a window over everything that waits for OK (or Show
//     Log). Several wait in turn. Each is logged as `level editor: ERROR - <title>: <reason>`.
// Drawn in every frame of the editor mode (the Start page, editing, play: shell::dialogs).
namespace frontend::level_editor::log_panel {

// The log's lines kept from now on (once; the editor mode's start).
void prepare();
// The window's switch (Window > Log).
bool* open_flag();
// An error dialog: `title` (short: "Couldn't save"), `reason` (what happened and what the player can do).
void error(const std::string& title, const std::string& reason);
// The dialog showing now ("" none) and how many wait - for the automation channel (`fe editor dialog`).
std::string showing();
int waiting();
// The dialog showing answered (as its OK).
void dismiss();
// The window and the dialogs (inside the editor mode's frames).
void draw(const ux3::Fonts& fonts);

} // namespace frontend::level_editor::log_panel
