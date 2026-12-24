#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace frontend::level_editor::ux3 {
struct Fonts;
}
namespace frontend::level_editor::view_cam {
struct Rig;
}

// NOT ORIGINAL - making and sharing levels in the level editor (ours, round EDMAKE - the audit's F7 and F11):
//   - Save As (File > Save As...): the level being edited saved as a new edited copy of the same level, with a name of
//     its own - its files (cameras, trails, view, snapshots, card picture) copied along; from then on the editor edits
//     the new copy. The copy it came from stays as it was last saved.
//   - Rename (File > Rename Level...; the Start page's card menu): the copy's own name (its level properties' name -
//     the level select's and the Start page's title). For the copy being edited it is an edit like the Level panel's
//     (undo, saved with the level); for another copy its file is renamed in place.
//   - Duplicate (the Start page's card menu): another copy made of a saved one, named "<name> 2".
//   - Delete (the card menu): the copy's files moved into thug2-decomp-layouts\deleted (never lost: put back by hand).
//   - Share (File > Share Level...): Export writes one file, thug2-decomp-shared\<name>.thug2level - the copy's
//     layout, every file beside it, the prefabs made in its level and the prop packs it uses
//     (level_editor_make_rules.h: parts by kind, so what a later build keeps rides along with no change of the
//     format); Import reads one into a new copy of its level - its prefabs added where the prefab folder hasn't one
//     of that name, its prop packs cut out of the player's own game when they aren't there (never shipped in the file).
//     The level it was made in must be installed (a ported level: imported first).
// Never in a network session or a career-type mode (layout::get_refused).
namespace frontend::level_editor::levels {

// The shared levels' folder: thug2-decomp-shared in the game folder.
std::string shared_folder();

// Save As: the level being edited as a new copy named `name` (tidied: make_rules::tidy_name), saved. False: `message`
// why (not in a level, no name, refused, the save failed - the copy it came from is edited still).
bool save_as(const std::string& name, std::string* message);
// Rename the copy `key` (the one being edited: an undoable edit, saved with the level).
bool rename_copy(uint32_t key, const std::string& name, std::string* message);
// Another copy of the saved copy `key` (its name with a number); `made` its key.
bool duplicate_copy(uint32_t key, uint32_t* made, std::string* message);
// The saved copy `key`'s files moved aside into thug2-decomp-layouts\deleted (not the copy being edited).
bool delete_copy(uint32_t key, std::string* message);
// Export the saved copy `key` (its saved layout, not unsaved changes) to the shared folder; `path` the file written.
bool export_copy(uint32_t key, std::string* path, std::string* message);
// Import a shared level's file into a new copy (`made`: its key, `load`: its level's load script). Its prop packs
// are cut out (the content tools, as the Content Browser cuts them) when they aren't there: `waited` true when that ran.
bool import_file(const std::string& path, uint32_t* made, uint32_t* load, std::string* message);
// The shared folder's files (names, sorted).
std::vector<std::string> shared_files();

// (round EDMAKE2) The level card's picture (the Level Card window's Take Picture; `fe editor level card shot <n>`): one
// frame of the game seen from camera bookmark `bookmark` (1..9 - level_editor_camera.h), drawn with no overlay - the
// editor's UI and lines and the game's HUD hidden (the editor's extension's hides_overlays: the frame goes to the
// window, not the Scene panel) - and read back by the screenshot key's own path (ext::request_event_shot with a fixed
// file: devtools/screenshot.h) into the copy's card picture, layout::card_picture_path (the Start page's card and the
// Level Card window show it; it goes with the copy's other files). The steps: make_rules::card_step, a frame each;
// the camera put back after. False (`message` why): no edited copy open, no such bookmark, a shot under way.
bool take_card_picture(int bookmark, std::string* message);
// Every editor frame (level_editor_frame.cpp, with the editor's camera): the shot's step.
void tick_card_picture(const view_cam::Rig& rig);
// True while the shot's frames are drawn clean.
bool card_picture_frame();
// A shot under way (the camera keys left alone meanwhile).
bool card_picture_busy();
// Bumped each time a card picture is written (the Level Card window reads its preview again).
uint32_t card_picture_generation();

// The UI (level_editor_levels_ui.cpp, ImGui): the File menu's items; the dialogs (Save As, Rename, Share) from the
// shell's dialogs (every frame of the editor mode and of the editor); a card's menu on the Start page.
void file_menu_items();
void dialogs(const ux3::Fonts& fonts);
void ask_rename(uint32_t key, const std::string& name);
void card_menu(uint32_t key, const std::string& title);

// The automation channel's `fe editor level ...`: saveas <name> | rename <key> <name> | duplicate <key> |
// delete <key> | export <key> | import <file> | copies. "ok ..." or "error: ...".
std::string automation(const std::vector<std::string>& words);

} // namespace frontend::level_editor::levels
