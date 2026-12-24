#pragma once

#include <cstddef>
#include <string>

// NOT ORIGINAL - the level editor's own text in the player's language (ours; round EDUI). The editor's text is written
// in English in the code; each piece shown goes through tr, which gives its translation from the language's table:
// plugins\editor_text_<code>.txt beside the editor plugin, <code> the game's language (game_config::language_code -
// [features] language=, else the game's own: "fr", "de"...; ui_rules::table_file_for). English's table,
// editor_text_en.txt, is shipped: every text tr is given in the code (made by `node tools/editor_text.ts --write`, kept
// in step by its test), each its own translation - copy it to editor_text_<code>.txt and translate the right-hand
// side. A text missing from the table shows in English. The table's format: level_editor_ui_rules.h (parse_table).
//   - A label with an ImGui id ("Log###editorLog", "Save##prompt") has only its shown part translated; the id stays.
//   - A text made at run time (a message: "Placed bench01") is matched against the table's %s patterns
//     ("Placed %s") - ui_rules::translate.
// Where it is applied: the messages (hud::get_message), the error dialogs, the action registry's names, tips and
// categories (menus, the command search, the Keymap, the hints), the menus, the Start page, Open Level, Import, the
// prompts, the status bar, the Log, the Preferences and the panels' own labels.
namespace frontend::level_editor::lang {

// The table read for the game's language (again: a language changed since) - the editor mode's start and each editor
// start; logged once: the file, its entries, lines it skipped.
void load();
// `english` in the player's language. The pointer stays good until the next load (the table's text, or `english`).
// For a literal (a bounded set: a label with an id is kept once made); a text made at run time takes the other.
const char* tr(const char* english);
std::string tr(const std::string& english);
// The language in use ("en", "fr"...) and the table's size (0: none - English).
const std::string& code();
std::size_t entries();

} // namespace frontend::level_editor::lang
