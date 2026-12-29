#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "editor/level_editor_script_rules.h"

// NOT ORIGINAL - the level editor's Script panel, the parts that need no game and no UI (ours; see
// level_editor_script_panel.h - round EDSCRIPTPANEL): how the script file's TypeScript is coloured, which commands it
// binds and where a new binding goes, what is being typed and what completes it, and the rule between the panel's
// unsaved text (a draft) and the file on disk. Proved by the editor's check program (src/editor/check/
// script_text_checks.cpp).
//
// Positions are lines from 0 and columns in code points (the file is UTF-8; the panel's widget counts the same for a
// line without tabs - the files the editor writes have none).
namespace frontend::level_editor::script_text {

using script_rules::Lang; // (round QEDIT) the file's language: TypeScript or Q - each function below reads the one given

// --- colouring ------------------------------------------------------------------------------------------------------

// What a piece of a line is. Commands are those the file binds (`const { ... } = cmd;`) and, after a dot (on(N.x).
// Obj_MoveToRelPos), any of the game's; a script name is the string of `script("<name>"`; a node name is `N.<name>`.
enum class Tok : uint8_t {
    kSpace,
    kKeyword,    // const, if, while, function*, yield*...
    kString,     // "..." and '...'
    kTemplate,   // `...` (may run over lines)
    kComment,    // // ... and /* ... */ (may run over lines)
    kNumber,
    kCommand,
    kScriptName,
    kNodeName,
    kPunct,
    kIdentifier,
};
struct Words {
    std::set<std::string> bound;    // the commands the file binds
    std::set<std::string> commands; // all the game's (members after a dot); empty: none known
    // (round QEDIT) Q's names have no N.: a value's name coloured as a node of the level / a script of the file when it
    // is one (both in lower case - QB names have no case)
    std::set<std::string> nodes;
    std::set<std::string> scripts;
};
// What came before on the line, for the next token: `script` then `(` makes the next string a script name; a `.`
// makes the next identifier a member.
struct Context {
    int script_step = 0; // 1 after `script`, 2 after its `(`
    bool after_dot = false;
    // (round QEDIT) Q: a token seen on the line (its first word is the statement's command), a command next (after if,
    // else, !, obj:), a value just ended (a '-' straight after it is the operator, else a number's sign)
    bool q_seen = false;
    bool q_command_next = false;
    bool q_value_ended = false;
};
// The next token of `rest` (at least one code point): its length, its kind in `tok`; `context` moved on. Q (round
// QEDIT): // and /* */ comments, "..." and %"..." strings, numbers and #hex checksums, <name> parameters, NeverScript's
// keywords, a statement's command (its first word; after if / else / ! / obj:), `script <name>`'s name, a field's
// name (before '='), a value's name (a node or a script of the file when Words knows it) - the rules of the TextMate
// grammar tools/vscode-neverscript/syntaxes/neverscript.tmLanguage.json.
std::size_t next_token(std::u32string_view rest, const Words& words, Context* context, Tok* tok, Lang lang = Lang::kTs);

// A whole line coloured, carrying a /* comment or a ` template over from the line before (`state`, left for the
// next line). The panel's widget does the comments and templates itself (its language's markers) and calls
// next_token for the rest; this is the same rule for a line at once.
enum class LineState : uint8_t { kCode, kBlockComment, kTemplate };
struct Span {
    std::size_t from = 0, length = 0; // code points
    Tok tok = Tok::kSpace;
};
std::vector<Span> colour_line(std::string_view utf8, const Words& words, LineState* state, Lang lang = Lang::kTs);

std::u32string to_u32(std::string_view utf8);
std::string to_utf8(std::u32string_view text);
bool is_word_char(char32_t c);

// --- bindings -------------------------------------------------------------------------------------------------------

// Every name the file binds from cmd (`const { A, B } = cmd;`, over lines too; `A: B` binds B).
std::set<std::string> bound_names(std::string_view text);

// A change to the text: lines [line, end_line) ... as code points [column on line, end_column on end_line) replaced.
struct Edit {
    int line = 0, column = 0;
    int end_line = 0, end_column = 0;
    std::string text;
};
// The names the file's own lines bind - its `const { ... } = cmd;` lines outside the editor's regions. The commands
// region binds only what the editor's regions call and drops a name once none does, so the modder's code counts only
// on these (a name bound in both is the same command - the compiler accepts it).
std::set<std::string> own_bound_names(std::string_view text);
// The edit that binds `name` on the file's own cmd line: the first `const { ... } = cmd;` outside the editor's
// regions gets it at its end; none there: a line of its own after the `import ... from "qb"` line. False: the file's
// own lines bind it already (own_bound_names).
bool add_binding(std::string_view text, const std::string& name, Edit* edit);
// The text with an edit made.
std::string apply_edit(std::string_view text, const Edit& edit);

// --- completion -----------------------------------------------------------------------------------------------------

// What is being typed at `column` of a line: a command (bare: bound from cmd), a member (after `cmd.` or `).`: no
// binding needed), a node (after `N.`); none in a string, a comment or after another dot.
enum class Where : uint8_t { kNone, kCommand, kMember, kNode, kField }; // (kField: a call's field name - the editor's help finds it, round EDHINTS)
struct Typed {
    Where where = Where::kNone;
    int start = 0;      // the word's first column
    std::string prefix; // the word up to the column
};
// Q (round QEDIT): after `obj:` a member, after `=` a value (kNode: the level's nodes, the file's scripts), a
// parameter's <name> or a new script's name nothing, else a command (the help makes a call's field of it).
Typed typed_at(std::string_view line_utf8, int column, Lang lang = Lang::kTs);

enum class ItemKind : uint8_t { kCommand, kScript, kNode, kField }; // (kField: a call's field name - round EDHINTS)
struct Item {
    std::string label;
    ItemKind kind = ItemKind::kCommand;
    std::string hint;           // the command's parameters, when known
    bool needs_binding = false; // a bare command the file doesn't bind yet
    std::string suffix;         // (round QEDIT) put after the label: Q's field "=" ("" nothing)
    std::string detail;         // (round EDOCS) shown under the list while chosen: a field's documentation ("" none)
};
struct Sources {
    std::vector<std::string> commands; // the game's
    std::vector<std::string> scripts;  // the file's
    std::vector<std::string> game_scripts; // (round EDHINTS) the game's (script facts: those loaded now), after the commands
    std::vector<std::string> nodes;    // the level's
    std::set<std::string> bound;
    bool binds = true; // (round QEDIT) a bare command needs binding from cmd (TypeScript; Q has no bindings)
    Lang lang = Lang::kTs; // (round QEDIT) whose keywords complete nothing
    const std::map<std::string, std::string>* hints = nullptr; // command -> its parameters (looked for as spelled, then in lower case)
};
// What completes `typed`: names starting with the prefix first (any case), then those holding it; scripts before
// commands for a bare call, nodes before scripts after N.; at most `limit`.
std::vector<Item> complete(const Typed& typed, const Sources& sources, std::size_t limit);

// The commands' parameters from a commands.d.ts (tools/qbjs/types.ts writes it into thug2-decomp-ts\types: `export
// declare function <name>(<parameters>): Command;`) - each command's "(<parameters>)".
std::map<std::string, std::string> parse_command_hints(std::string_view dts);

// --- typing (level_editor_script_editor.h) --------------------------------------------------------------------------

// (round EDHINTS) Whether the frame's queued characters are text: not while Ctrl is held without Alt - a shortcut's
// (Ctrl+S's 's' when a tool or a remapper posts the key with its character), as Dear ImGui's InputText and VS Code
// drop them; Ctrl+Alt is AltGr and types (@ { [ on many European layouts).
constexpr bool takes_characters(bool ctrl, bool alt) { return !ctrl || alt; }

// What the place at `column` of `line` (both from 0) is inside, from the file's start: a string (or a template), a
// comment, or code.
enum class Inside : uint8_t { kCode, kString, kComment };
Inside inside_at(std::string_view text, int line, int column, Lang lang = Lang::kTs);
// The line (from 0) of the innermost bracket ( [ { still open at `column` of `line` - the opener a closer typed there
// belongs to; -1 none. Brackets in strings and comments don't count.
int opener_line(std::string_view text, int line, int column, Lang lang = Lang::kTs);

// Words on a line (code points), as VS Code's word keys see them with its default separators: a run of word
// characters (letters, digits, _ and everything else that is no separator), or a run of separators
// (`~!@#$%^&*()-=+[{]}\|;:'",.<>/?), white space between.
//   word_left / word_right: where Ctrl+Left / Ctrl+Right stop from `index` - the start of the word before / the end
//   of the word after, a separator standing alone against a word stepped over (`N.|seconds` goes to `|N`, `Wait|(1`
//   to `Wait(1|`); the line's start / end when there is none.
//   delete_word_left / delete_word_right: the other end of what Ctrl+Backspace / Ctrl+Delete take - two or more
//   blanks at the cursor: only them; else the blanks and the word (a lone separator is a word here).
//   word_at: the word [first, second) the place is in or touches (the one after it when it touches two); empty
//   (first == second) on white space or separators.
std::size_t word_left(std::u32string_view line, std::size_t index);
std::size_t word_right(std::u32string_view line, std::size_t index);
std::size_t delete_word_left(std::u32string_view line, std::size_t index);
std::size_t delete_word_right(std::u32string_view line, std::size_t index);
std::pair<std::size_t, std::size_t> word_at(std::u32string_view line, std::size_t index);
//   run_at: the run [first, second) of one kind - a word, separators or blanks - the character at `index` is in (a
//   double click's selection); at or past the line's end the line's last run; empty on an empty line.
std::pair<std::size_t, std::size_t> run_at(std::u32string_view line, std::size_t index);
// The brackets ( [ { ) ] } of a line's code up to `index` (those in its strings and after // not counted): how many
// it leaves open, and where its last closer with no opener on the line is (-1: none) - the end of something begun
// on a line above.
struct LineBrackets {
    int open = 0;
    int closer = -1;
};
LineBrackets line_brackets(std::u32string_view line, std::size_t index);

// --- the file and the draft -----------------------------------------------------------------------------------------

// The panel's text is a draft while it differs from `base` - the file's text as the panel last read, saved or folded
// it. When the file on disk is seen to change:
//   - the same as base: nothing (kSame);
//   - no draft (the panel shows base), or the draft already is what's on disk: the panel takes the disk's (kReload -
//     the cursor and scroll kept);
//   - a draft and a different disk: asked (kAsk) - Reload (the disk's) or Keep Mine (base moves to the disk's, the
//     draft stays and saving writes it). Never silently either side.
// The editor's own region writes don't ask: write_regions merges the regions into the disk's file AND into the draft
// (script_rules::merge_file, the same merge: a region as written replaced, one edited by hand kept, the rest untouched),
// and base moves to the disk's new text - so a block changed while the draft is open is in both, and the draft stays.
enum class OnDisk : uint8_t { kSame, kReload, kAsk };
OnDisk on_disk(const std::string& base, const std::string& panel, const std::string& disk);

// The lines `after` changes from `before`: the first line that differs, how many lines of `before` go and the text
// that comes in their place (whole lines, each with its '\n'). Common lines at both ends are left out, so the cursor
// above or below a change stays where it was.
struct LineChange {
    int line = 0;
    int old_lines = 0;
    std::string text;
    bool same = true;
};
LineChange line_change(std::string_view before, std::string_view after);

// The line ("<script>, line <n>" - script_rules::endless_loops) a problem text points at; 0 none.
int line_in(std::string_view where);

} // namespace frontend::level_editor::script_text
