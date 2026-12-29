#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "editor/level_editor_script_rules.h"

// NOT ORIGINAL - (round EDHINTS) what the Script panel knows of the commands a level's script file calls, and the
// help it gives from that - signature help, hover, a call's field names in completion, errors as you type - the parts
// that need no game and no UI (the panel: level_editor_script_panel.h; the widget's side: level_editor_script_editor.h
// script_editor::Assist). Proved by the editor's check program (src/editor/check/typing_checks.cpp).
//
// Two halves, so the Q (NeverScript text) editing that comes next reuses all but one:
//   - language-neutral: the facts (by command, script and field - what the game's own .qb files say, made on the
//     player's machine by tools/qbjs/script_facts.ts into thug2-decomp-ts\editor\facts.txt), the lookups, the texts
//     of a signature / hover / field list, the as-you-type check's timing;
//   - the syntax: where in a call the cursor is, what word is under the mouse, the file's own scripts - the Syntax
//     interface; TsSyntax reads the TypeScript form (docs/qb-ts.md), QSyntax (round QEDIT) Q - NeverScript's text
//     (docs/q-editing.md): a call there is a statement, `Command field=value Flag`, its fields `name=`, no brackets.
namespace frontend::level_editor::script_assist {

// --- the facts --------------------------------------------------------------------------------------------------------

enum class Kind : uint8_t { kCFunction, kScript, kMember, kOther };
enum class Waits : uint8_t { kNo, kYes, kMaybe };
// (round EDOCS) how fully a documented command was checked against the engine (data/script_docs/README.md):
// kNone undocumented; kHigh the handler and what its claims rest on were read; kMedium / kLow not all of it.
enum class Confidence : uint8_t { kNone, kHigh, kMedium, kLow };

struct FieldFact {
    std::string name;
    std::string description; // (round EDOCS) the documentation's text ("" none)
    std::string types; // "int 3, float 1" (most seen first)
    int calls = 0;     // the game's calls that pass it
    std::string value; // a script's default ("" none; "(flag)" a bare default flag)
    bool read = false; // a script reads it (p.name)
};
// (round EDOCS) a documented flag (a name passed bare)
struct FlagDoc {
    std::string name;
    std::string description;
};
struct CommandFacts {
    std::string name;
    // (round EDOCS) the documentation (facts.txt's doc lines - tools/qbjs/script_facts.ts from
    // data/script_docs/commands.json); all empty for an undocumented command
    std::string description;             // the summary
    Confidence confidence = Confidence::kNone;
    bool missing = false;                // nothing defines it: calling it does nothing
    std::string source;                  // where the engine handles it (file:line)
    std::string returns;
    std::string waits_doc;               // whether it waits, as the documentation says
    std::string notes;
    std::vector<std::string> value_docs; // the unnamed values, in order
    std::vector<FlagDoc> flag_docs;
    Kind kind = Kind::kOther;
    Waits waits = Waits::kNo;
    int calls = 0;                       // the game's calls
    std::vector<std::string> where;      // a script's files ("this file, line 12" for the file's own)
    std::vector<std::string> components; // a member function's
    std::vector<FieldFact> fields;       // most passed first
    std::string values;                  // the unnamed values' types
    std::vector<std::string> flags;      // names passed bare, most passed first
    int line = 0;                        // a script of the file being edited: its line (from 1)
};
struct Facts {
    std::map<std::string, CommandFacts> commands; // by the name in lower case (QB names have no case)
    std::string key;                               // what they were made from (script_facts.ts)
};
// facts.txt read (its first line "thug2-decomp script facts 2"; false: not such a file).
bool parse_facts(std::string_view text, Facts* facts);
std::string lower(std::string_view text);
// The texts' lookup in the editor's text table (lang::tr; unset: English - the check program).
void set_translate(const char* (*translate)(const char*));
// A script only levels define (loaded with its level alone).
bool level_only(const CommandFacts& command);

// What the panel knows at a time: the game's facts, the file's own scripts (Syntax::file_scripts - they come first),
// and the game's asks: a node's description for N.<name>, whether a level's script is loaded now, whether a name is
// one of the exe's member functions (the facts say "other" for a name no script calls on an object).
struct Knowledge {
    const Facts* facts = nullptr;
    std::vector<CommandFacts> own;
    std::function<std::string(const std::string& node)> node_info;
    std::function<bool(const std::string& name)> loaded;
    std::function<bool(const std::string& name)> member;
    // The command named `name` (any case): the file's own script, else the game's (a level's script only while
    // loaded); null none known.
    [[nodiscard]] const CommandFacts* find(std::string_view name) const;
};

// --- the syntax -------------------------------------------------------------------------------------------------------

// Where in a command's call the cursor is.
struct CallSite {
    bool found = false;
    std::string command;    // the command called (its spelling in the file)
    bool on_object = false; // on(...).Command / cmd.Command / an object's
    int argument = 0;       // which argument (from 0) the cursor is in
    bool in_fields = false; // inside a { } given to the call
    std::string field;      // the field the cursor is at (its key, or the key whose value it is in)
    bool at_key = false;    // typing a field's name (after { or , in the braces)
    int key_start = 0;      // the key's first column
    std::string key_prefix; // the key up to the cursor
    int open_line = 0, open_column = 0; // the call's ( - one call while it stays the same
};
// What a word under the mouse (or the cursor, Ctrl+K Ctrl+I) is.
enum class WordKind : uint8_t { kNone, kCommand, kNode, kField, kScriptName };
struct Word {
    WordKind kind = WordKind::kNone;
    std::string name;
    std::string command; // a field's command
    int start = 0, end = 0;
};
class Syntax {
public:
    Syntax() = default;
    Syntax(const Syntax&) = delete;
    Syntax& operator=(const Syntax&) = delete;
    Syntax(Syntax&&) = delete;
    Syntax& operator=(Syntax&&) = delete;
    virtual ~Syntax() = default;
    // (round QEDIT) the language it reads - the texts below are written in it
    [[nodiscard]] virtual script_rules::Lang language() const = 0;
    // Positions: a line from 0 and a column in code points.
    [[nodiscard]] virtual CallSite call_at(std::string_view text, int line, int column) const = 0;
    [[nodiscard]] virtual Word word_at(std::string_view text, int line, int column) const = 0;
    // The scripts the file defines, with their defaults and the parameters they read (kind kScript, line set).
    [[nodiscard]] virtual std::vector<CommandFacts> file_scripts(std::string_view text) const = 0;
};
// The TypeScript form's (docs/qb-ts.md): a command call is `Name(`, `on(...).Name(`, `cmd.Name(` or `fn.Name(` - not
// a qb helper (script, vec, f...) nor a keyword; its fields the { } given to it.
class TsSyntax final : public Syntax {
public:
    [[nodiscard]] script_rules::Lang language() const override { return script_rules::Lang::kTs; }
    [[nodiscard]] CallSite call_at(std::string_view text, int line, int column) const override;
    [[nodiscard]] Word word_at(std::string_view text, int line, int column) const override;
    [[nodiscard]] std::vector<CommandFacts> file_scripts(std::string_view text) const override;
};
// (round QEDIT) Q's (NeverScript's text): a statement is a call - its first word the command (after `if`, `else if`,
// `!`; `obj:Command` on an object), its fields `name=value` at its top level, its other words values and flags; it
// ends with its line (a `\` at a line's end carries it on); `{` at a line's end after `script`, `if`, `while`... opens
// a block of statements, any other `{` a structure value. The file's scripts: `script <name> <defaults> {`, the
// parameters they read `<name>`.
class QSyntax final : public Syntax {
public:
    [[nodiscard]] script_rules::Lang language() const override { return script_rules::Lang::kQ; }
    [[nodiscard]] CallSite call_at(std::string_view text, int line, int column) const override;
    [[nodiscard]] Word word_at(std::string_view text, int line, int column) const override;
    [[nodiscard]] std::vector<CommandFacts> file_scripts(std::string_view text) const override;
};

// --- the texts --------------------------------------------------------------------------------------------------------

// Signature help: the call's pieces (the command, each field, the values), the one being typed marked, and two lines
// of detail - the marked one's facts and what the command is.
struct Piece {
    std::string text;
    bool active = false;
};
struct Signature {
    std::vector<Piece> pieces;
    std::string detail; // the active piece's facts
    std::string doc;    // (round EDOCS) the active field's / flag's / values' text, else the command's summary
    std::string about;  // what it is, whether it waits
};
constexpr std::size_t kMostSignatureFields = 8;
// Q (round QEDIT): `Command name=int speed=float ... values Flag | Flag` - no brackets, no N.
Signature signature(const CommandFacts& command, const CallSite& site, script_rules::Lang lang = script_rules::Lang::kTs);
// What it is: "C function", "Script - scripts\game\x.qb", "Member function (motion)"..., and "Waits" / "Returns at
// once" / "May wait" (round EDOCS: the documentation's "Waits: ..." when it has one; "Not a command of this game"
// for a missing one).
std::string about(const CommandFacts& command);
// A field's line: "Speed: int, float - passed 877 times - default 10".
std::string field_line(const FieldFact& field);
// (round EDOCS) "Not fully checked - ..." for a medium or low entry ("" otherwise): nothing shown as certain that isn't.
std::string not_fully_checked(const CommandFacts& command);
// The hover's lines for a word (empty: nothing known). (round EDOCS) `bright`, when given: how many of the first
// lines are the title and the documentation's summary (drawn as text; the rest dimmer).
// Q (round QEDIT): names without N.; a value's name that is no node but a command or script told as one.
std::vector<std::string> hover(const Word& word, const Knowledge& knowledge, script_rules::Lang lang = script_rules::Lang::kTs,
                               std::size_t* bright = nullptr);
// The completion list's parameter text for a command: "(name, Speed, time, ...)".
std::string hint(const CommandFacts& command);
// (round EDOCS) the completion list's detail for the chosen command: its summary (and not_fully_checked) - "" none.
std::string completion_detail(const CommandFacts& command);
// The fields that complete a key being typed in a call's braces (the command's, those starting with the prefix
// first): their names and lines (round EDOCS: and the documentation's text).
struct FieldItem {
    std::string name;
    std::string line;
    std::string description;
};
std::vector<FieldItem> complete_fields(const CommandFacts& command, std::string_view prefix, std::size_t limit);

// --- errors as you type -----------------------------------------------------------------------------------------------

// The draft checked by the save's compiler (without saving or loading it) once typing pauses: `pause_ms` after the
// last change, one check at a time, its result kept for the text it was of.
constexpr uint32_t kCheckPauseMs = 800;
struct DraftCheck {
    std::string seen;         // the text last seen
    uint32_t changed_at = 0;  // when it last changed
    bool running = false;
    std::string running_text;
    bool have = false;        // a result
    std::string checked;      // the text it is of
    bool failed = false;
    int line = 0;             // from 1; 0 none
    std::string error;
};
// The frame's text noted; true: a check of it is due now (not already checked or running, `pause_ms` quiet, and a
// draft - text != saved).
bool check_due(DraftCheck* check, const std::string& text, const std::string& saved, uint32_t now, uint32_t pause_ms = kCheckPauseMs);
void check_started(DraftCheck* check, const std::string& text);
void check_finished(DraftCheck* check, bool failed, int line, const std::string& error);
// The error to mark: with no draft the file's compile (`file_*`); with one, the last check of a draft (its line as it
// was), until then the file's.
struct Mark {
    bool failed = false;
    int line = 0;
    std::string error;
    bool draft = false;
};
Mark mark_for(const DraftCheck& check, const std::string& text, const std::string& saved, bool file_failed, int file_line, const std::string& file_error);

} // namespace frontend::level_editor::script_assist
