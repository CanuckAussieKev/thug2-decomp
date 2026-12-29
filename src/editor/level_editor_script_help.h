#pragma once

#include <string>

#include "editor/level_editor_script_assist.h"
#include "editor/level_editor_script_rules.h"

// NOT ORIGINAL - (round EDHINTS) what the Script panel's help needs from the game folder and the editor's tools (the
// help itself: level_editor_script_assist.h, level_editor_script_editor.h script_editor::Assist):
//   - the script facts: the editor's tools run tools/qbjs/script_facts.ts (editor-tools\pipeline\script_facts\) on the
//     player's own game files once a session, when the Script panel first opens (or Open Outside is used) - it makes
//     thug2-decomp-ts\editor\facts.txt again only when the game's scripts changed, and writes VS Code's files beside
//     the level script files (thug2-decomp-layouts\types\qb.d.ts, commands.d.ts, tsconfig.json). facts.txt is read
//     on a thread of its own (it is a few MB) - the help has it once that is done;
//   - errors as you type: the draft compiled by the save's compiler (core's compile_qb, as script_file's watcher
//     runs it) from thug2-decomp-ts\editor\draft\<key>.editor.ts into a .qb there that nothing loads - in a child
//     process, never holding a frame; one at a time.
namespace frontend::level_editor::script_help {

// Each frame the panel is up: the children looked at, the facts taken once read.
void tick();
// The facts made (once a session; nothing when the tools aren't installed).
void make_facts();
// The facts read (null: none yet).
const script_assist::Facts* facts();
// A draft checked: false when it can't be (no tools, not in a level, a check running).
// (round QEDIT) In Q: NeverScript's compiler (editor-tools\\ns.exe) on its own.
bool start_draft_check(const std::string& text, script_rules::Lang language = script_rules::Lang::kTs);
// The check finished (once): true with what the compile said, read as a save's (script_rules::parse_fault).
bool draft_check_done(bool* failed, int* line, std::string* error);

} // namespace frontend::level_editor::script_help
