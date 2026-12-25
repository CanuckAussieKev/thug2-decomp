#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace frontend::level_editor::ux3 {
struct Fonts;
}

// NOT ORIGINAL - the editor mode's Import Level window (ours, at the user's request: levels of the other Tony Hawk games
// the user has installed - THPS2, THPS3, THPS4, THUG, THAW, Project 8, Proving Ground - converted into THUG2's and
// edited and played like THUG2's own).
//   - File > Import Level... (and the Start page's Import Level button) opens it. Browse... picks the other game's
//     folder (the system's folder dialog; the folder last used for each game is remembered); the game is told from its
//     files and its levels listed - title, place, whether it is imported already, whether it fits a retail install.
//   - Import converts the checked levels, then makes the data overlay again (the level list the game reads): the content
//     pipeline's editor_import/import_levels.ts, run by the Node runtime in the editor's tools folder (editor-tools\
//     beside the exe: node.exe, ns.exe, the pipeline and its level converters - tools/editor_tools.ts). Each step is a
//     child process (platform/child_process.h): no console, its output shown in the window as it comes, Cancel ends it
//     and everything it started. A step that fails says why (the tool's last error line) and the rest don't run.
//   - Where the levels go: one setting (output_folder: the game folder; thug2-decomp.ini [editor] import_output=
//     another) - the converters' staging folders <output>\thug2-decomp-<game> and the overlay <output>\thug2-decomp-data,
//     as the converters' --thug2. The other game's folder is only read.
//   - Afterwards the level list scripts are read again (levels.qb, the level select's) so the levels are on the Start
//     page and in Open Level at once, a section per game - whatever level is up (round EDMAKE4). A row of an imported
//     level opens it (Open).
//   - Retail: the Retail column shows what the pipeline's budget checker says of each imported level - "OK" or "Too big:"
//     and the limit - for the retail THUG2 folder's original limits, or the raised ones with "Install the limits DLL"
//     ticked (the checker runs after each listing and whenever either setting changes). Export to Retail Install
//     installs the checked imported levels into that folder (kRetailExportTool install) - with the tick, the
//     retail-limits DLL (editor-tools\retail_limits\dinput8.dll) beside its THUG2.exe too; without it, an export
//     takes that DLL out again - and Uninstall takes everything the export installed out again; the folder is
//     remembered ([editor] retail_folder=, the tick in retail_raised_limits=). Their output is shown like the
//     converters'.
// [editor] tools_folder= in thug2-decomp.ini points at another tools folder (a development build's out\editor-tools).
namespace frontend::level_editor::import {

// The content pipeline's export to a retail THUG2 install (its path under editor-tools\pipeline): install | uninstall |
// check --retail <THUG2 folder> --from <output folder> [--levels a,b] [--raised-limits --limits-dll <dinput8.dll>].
inline constexpr const char* kRetailExportTool = "retail/retail_export.ts";
// The bake of a layout (the decomp's tools/game/apply_layout.ts), bundled with the tools (tools/editor_tools.ts): the
// retail export bakes the layouts of THUG2's own levels with it (--bake).
inline constexpr const char* kBakeTool = "bake/apply_layout.ts";

// Opens the window (`folder`: a game folder to list at once; empty: the last one used).
void open_window(const std::string& folder);
// The window, inside the editor's frames (shell::dialogs). Ticks the running step too.
void window(const ux3::Fonts& fonts);
// Whether a step runs (the window's Import, or a listing). (EDSAFE) A busy state the shell respects: Open, Play and
// Exit (the window's X too) wait for it - say_busy brings the window up with why; the window's Cancel stops it
// (the data overlay is made beside the one in use and swapped in only when the step worked - make_menu_level.ts - so
// a step stopped part way, or the game closed during one, leaves the game's files as they were).
bool busy();
void say_busy(const std::string& why);

// (round EDMAKE3) File > New Level: a window asking the level's name; Make runs the content pipeline's
// editor_import/import_levels.ts new (an empty lot - ground, its collision, a sky, the Player1 / Player2 / MultiPlayer
// restarts - in <output>\thug2-decomp-new, its levels.json entry the level list's YOUR LEVELS), then the level list
// again (as an import's), then opens the new level in the editor (shell::open_imported). A busy step like an import's.
void open_new_level();
// The automation channel's `fe editor newlevel <name>`: made and opened; automation_done's result "ok Made <name>".
void automation_new_level(const std::string& title);
// (round EDIMPORT) New Level's Start from: a Create-A-Park park (the player's Save\<name>.PRK, the game's premade
// Data\CustomParks\custom<n>.prk, or any .prk browsed for) made into a level of its own - the content pipeline's
// import_levels.ts park, from the game's own park pieces as the park editor builds the park -, or a model browsed for
// (.gltf / .glb / .obj - import_levels.ts mesh --as level: its geometry, pictures and collision, a sky, restarts on it);
// then the level list and the level opened, as an empty lot's. A park's gaps and Create-a-Goal goals are the park
// editor's own: the message names how many stay behind. The automation channel's `fe editor newfrom <park or model>`
// makes one under the file's name.
void automation_park_level(const std::string& park);
// (round EDIMPORT) File > Import Model...: the system's file dialog for a model (.gltf / .glb / .obj); its parts made
// pieces the Content Browser lists and places like any level's (import_levels.ts mesh --as props: a source of the
// browser's of its own, <output>\thug2-decomp-props\models), the browser's catalogue made again. The folder is
// remembered ([editor] model_last=). `fe editor importmodel <model>` does it without the dialog.
void open_model();
void automation_model_props(const std::string& model);

// The automation channel's (shell::screen_command: fe editor import <folder> | importrun <level>... | importwait):
// open the window on a folder and list it; check those levels and import them. `result` once done: "ok ..." or
// "error: ...".
void automation_list(const std::string& folder);
void automation_import(const std::vector<std::string>& levels);
bool automation_done(std::string* result);
// "idle", "listing", "converting", "building", "exporting", "failed", "done", "checking", "making" (the status line's).
const char* phase_name();

// The folder the converted levels and the overlay go to (the converters' --thug2).
std::string output_folder();
// The editor's tools folder (editor-tools\ beside the exe, or [editor] tools_folder).
std::string tools_folder();

} // namespace frontend::level_editor::import
