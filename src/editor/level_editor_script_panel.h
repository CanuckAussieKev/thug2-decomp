#pragma once

#include <string>
#include <vector>

#include "editor/level_editor_script_rules.h"

struct ImFont;

// NOT ORIGINAL - the level editor's Script panel (ours; see level_editor_script.h - round EDSCRIPTPANEL): the edited
// level's script file (<layouts>\<key>.editor.ts; round QEDIT: or .editor.ns, in Q - its toolbar's Q / TypeScript
// switch, and Delete - docs/q-editing.md) edited inside the editor, in a dockable window, after VS Code's
// editor - the text in JetBrains Mono with line numbers, find (Ctrl+F), undo, matching brackets, TypeScript colours
// (keywords, strings, comments, numbers; the commands the file binds, the scripts it defines, the N. names - each its
// own colour), a compile error marked on its line, the editor's regions marked in the gutter (their label on hover;
// one edited by hand in amber, with Write Again), and completion while typing (Ctrl+Space too): the game's commands,
// the file's scripts, the level's node names after N. - a command the file doesn't bind yet is added to its own
// `const { ... } = cmd;` line. The pure parts: level_editor_script_text.h.
//   - One path: Save (Ctrl+S) writes the file; the editor's watcher (level_editor_script.h) compiles and reloads it,
//     as it does a save from any program. The status line says saved / unsaved and the compile's state.
//   - The file is the one truth; the panel's unsaved text is a draft (script_text::on_disk has the rule): the file
//     changed on disk with no draft - the panel reloads, keeping the cursor and scroll; with one - it asks (Reload /
//     Keep Mine). The editor's own region writes go into the draft too (regions_written), so they never cost it.
//   - Opened from Window > Script (Alt+S), the Inspector's Edit Script (unless Preferences' Edit Scripts Outside:
//     the outside program, script_file::edit_script), its Show Code on a block or a script goal (at its region), and
//     Problems (a script problem: at its line). Open Outside is still there.
// The draft of another copy is kept while the editor runs (going back to that level brings it back).
namespace frontend::level_editor::script_panel {

void open();
void toggle();
// Opened at a line of the file (from 1) / at a region ("<kind> <key>": its begin line).
void open_at_line(int line);
void open_at_region(const std::string& region);
// The Inspector's Edit Script: the panel, or the outside program when Preferences say so.
void edit_script();

// Drawn each editor frame (level_editor_ui.cpp tick_cycle).
void pane(float scale, ImFont* mono, ImFont* small_font);

// script_file wrote the file (`disk_text`: its regions merged in): a draft gets the same merge, no draft takes the
// file's text; either way the panel's base is the file's new text (not asked about).
void regions_written(const std::string& disk_text, const std::vector<script_rules::Region>& regions, const std::string& header);
// Write Again: the region taken out of the draft too, before the editor writes it again.
void region_taken_back(const std::string& region);

} // namespace frontend::level_editor::script_panel
