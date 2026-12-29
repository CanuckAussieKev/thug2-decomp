#pragma once

#include <string>
#include <vector>

#include "editor/level_editor_script_rules.h"

struct ImFont;

// NOT ORIGINAL - the level editor's script file, its blocks and the script goals (ours; see level_editor.h - round
// EDSCRIPT, the audit's G5, G4 and G3).
//
// The file: each edited copy has its own scripts, thug2-decomp-layouts\<key>.editor.ts beside its layout - one of the
// copy's own files (level_editor_layout.h "edited copies": "<key>.<rest>"), so Save As, Duplicate and a shared
// level take it along. It is TypeScript in the form docs/qb-ts.md describes, compiled to QB by the level editor's
// tools (editor-tools\: Node and the content pipeline's level converter core - its level_port/qbts/compile_qb, as
// every unpacked game's scripts are) into <key>.editor.qb, and that is defined through the game's own loader
// (Scripts::load_qb_data, the file "editor\<key>.editor.qb") - in either script mode: TypeScript mode reads a file
// made in memory as QB (script_qb/ts_bridge.cpp load_standalone). One path: the blocks, the script goals and the
// modder's own scripts all come from the .ts.
// (round QEDIT) And in Q - NeverScript's text, <key>.editor.ns (docs/q-editing.md): the two files are kept in step,
// the one changed compiled by tools/qbjs/q_text.ts (editor-tools\pipeline\script_facts\: core's compiler or
// NeverScript's) and the other written again from its .qb with the regions put back (script_rules::regenerate). The
// copy's language (language(): the panel's switch, [editor] script_lang_<key>=) is the file the regions are written
// into, Open Outside opens and Write Again rewrites.
//   - Written: the editor writes its blocks and script goals into the file as regions (// editor:begin ... //
//     editor:end, level_editor_script_rules.h), again whenever they change; the rest of the file is the modder's and
//     is never touched, and a region edited by hand is left as it is (listed in Problems: "edited by hand").
//   - Compiled whenever the file changes on disk (looked at twice a second: a save in the modder's editor reloads it
//     without leaving the level, editing or playing), and when the level loads with a .qb older than its .ts; a
//     .qb as new as its .ts is loaded as it is (no tools needed to play a level made elsewhere).
//   - A compile error goes into Problems (Script) with its line, and into the log.
//   - Edit Script opens it in the editor's Script panel (round EDSCRIPTPANEL - level_editor_script_panel.h), or with
//     Preferences' Edit Scripts Outside ([editor] script_outside=1) and the panel's Open Outside in the modder's own
//     editor ([editor] script_editor=, else Windows' "edit" for the file, else Notepad); it is made first (its header)
//     when there is none.
// When the scripts run (the edited copy played: the editor stopped, or the level picked as EDITED): the setup script
// (ed_script_setup - each object block's handler on its object) after each load, and each script goal's add script
// (<goal>_add) when the goals are put in play (level_editor_goals.h) - again after a reload.
//
// Blocks (G4): layout records `block ...` (level_editor_script_rules.h), each one script of the file. The Inspector's
// Scripts section makes, edits and removes them; each change is one undo step (the layout put in place again).
// An "entered" block's trigger volume runs it: its trigger becomes Run a Script with the block's script.
namespace frontend::level_editor::script_file {

// Registers the layout's `block` records; once (level_editor.cpp's prepare_all).
void prepare_all();
// The current copy's files ("" not in a level).
std::string ts_path();
std::string qb_path();
// (round QEDIT) The copy's Q file (<key>.editor.ns - NeverScript's text, docs/q-editing.md), and the file in the copy's
// language - the one the Script panel edits and the regions are written into.
std::string ns_path();
std::string script_path();
// The copy's language: [editor] script_lang_<key>= (ts / q) as the panel's switch left it; none - Q when the copy has a
// .ns and no .ts or when the game runs QB scripts ([features] ts_scripts=0), else TypeScript. Both files are kept in
// step: the one changed is compiled and the other made again from its .qb (script_rules::regenerate).
script_rules::Lang language();
// The copy's language switched (remembered in the ini); its file made from the other's when it isn't there.
bool set_language(script_rules::Lang lang, std::string* message);
// The copy's file isn't there yet but the other language's is: it is being made (the panel waits).
bool file_coming();
// Both files and the .qb deleted, its script goals out of play and nothing of it run again (the editor writes its
// regions into a new file when it has any).
bool delete_script(std::string* message);

struct Status {
    bool have_tools = false;   // the editor's tools are installed (Node and the pipeline)
    bool compiling = false;
    bool loaded = false;       // the .qb defined (this level)
    bool failed = false;       // the last compile failed
    int line = 0;              // its line (0: none)
    std::string error;         // what it said
    std::vector<std::string> by_hand; // regions kept as edited by hand ("block ed_block01")
    std::vector<std::string> scripts; // the scripts loaded: those of the text the loaded .qb was compiled from
    std::vector<std::string> defined; // the scripts the file's text defines now (more than `scripts` while it doesn't compile)
    std::vector<std::string> endless; // its loops that can never wait (script_rules::endless_loops)
    script_rules::Lang error_lang = script_rules::Lang::kTs; // (round QEDIT) the language of the file the error is in
    std::string other_error; // the other language's file not made again (why) - the .qb is loaded all the same
};
const Status& status();

// Opens the file in the modder's editor outside (made first if there is none). `message` says what happened.
bool edit_script(std::string* message);
// The file made (its header and regions) when there is none.
void ensure_file();
// The file written (its regions) and compiled now. False: not written (`why_not`, when given, says why).
bool reload_now(std::string* why_not = nullptr);
// Each frame (level_editor_frame.cpp tick_level_systems): the file watched, the compile, the setup.
void tick();
// The editor starting / stopping.
void kickoff();
void halt();
// The script goals put in play (level_editor_goals.cpp put_in_play: their play nodes made) - their add scripts run
// once the file is loaded; none: they're out of play.
void play_goals(const std::vector<std::string>& ids);

// Blocks.
const std::vector<script_rules::Block>& blocks();
// A new block on `owner` (an object, or a trigger volume for kEntered) - one undo step; its id in `id`.
bool add_block(const std::string& owner, script_rules::When when, std::string* id, std::string* message);
bool set_block(const script_rules::Block& block, std::string* message);
bool delete_block(const std::string& id, std::string* message);
// A region the editor no longer writes because it was edited by hand: written again from the editor's records
// (the hand edit lost - `key` "<kind> <key>").
bool take_back(const std::string& region, std::string* message);

// The scripts a script field can pick: the file's, then those of the level's (its nodes' TriggerScripts).
std::vector<std::string> file_scripts();

// For the Problems window (level_editor_checks.cpp): the compile error, regions edited by hand, blocks that can't work.
struct Problem {
    bool error = false;
    std::string text;
    std::string node;   // the thing it is about ("" none)
    int line = 0;       // (round EDSCRIPTPANEL) the file's line it is at (from 1; 0 none)
    std::string region; // or the region ("<kind> <key>") - the Script panel opens there
};
std::vector<Problem> problems();

// The Inspector's Scripts section (Edit Script, Reload, the blocks).
void inspector_section(ImFont* mono, ImFont* small_font);
// Once a frame while the editor runs: what the UI asked for.
void tick_frame();

// `fe editor script ...` (automation): status | write | reload | edit | scripts | blocks | block add <owner> <when>
// [event|goal|radius] | block step <id> <step text> | block clear <id> | block delete <id> | block show <id> |
// takeback <kind> <key> | panel [line] (the Script panel opened) | run <script> | goal add <type> (a script goal where the view looks) | goal set <id>
// count|name|text <value> | gap <start node> <end node> <type> <score> <name> (a gap, its ends on rail points or
// pieces: level_editor_gap_wizard.h's automation).
std::string automation(const std::vector<std::string>& words);

} // namespace frontend::level_editor::script_file
