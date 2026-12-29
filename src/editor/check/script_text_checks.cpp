// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the Script panel's rules that need no game and no
// UI (editor/level_editor_script_text.h, round EDSCRIPTPANEL), offline:
//   - colouring: keywords, function* / yield*, strings, template literals and comments over lines, numbers, the
//     commands the file binds (and a member's after a dot), script("<name>")'s name, N.<name>;
//   - bindings: every name a `const { ... } = cmd;` binds; a new one added to the file's own line (never inside an
//     editor region), a line of its own after the import when there is none; nothing when it is bound already;
//   - completion: what is being typed (a command, a member, a node; nothing in a string or a comment) and what
//     completes it, in order, with the binding it needs and the hint a commands.d.ts gives;
//   - the regions as the panel shows them (lines, edited by hand, labels), Write Again's cut;
//   - the draft and the disk: reload, ask, nothing; an editor region write folded into a draft keeps the draft's own
//     edits; the line change a reload or a fold makes.
// Run from editor_check.cpp's main (script_text_checks()).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "editor/level_editor_script_rules.h"
#include "editor/level_editor_script_text.h"

namespace {

namespace st = frontend::level_editor::script_text;
namespace sr = frontend::level_editor::script_rules;

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
}

// The kind of the span holding code point `at` of `line`.
st::Tok tok_at(const std::string& line, std::size_t at, const st::Words& words, st::LineState state = st::LineState::kCode)
{
    for (const st::Span& span : st::colour_line(line, words, &state)) {
        if (at >= span.from && at < span.from + span.length) {
            return span.tok;
        }
    }
    return st::Tok::kSpace;
}

std::size_t find(const std::string& line, const std::string& part) { return st::to_u32(line.substr(0, line.find(part))).size(); }

void check_colouring()
{
    st::Words words;
    words.bound = {"Wait", "SendException"};
    words.commands = {"Wait", "Obj_MoveToRelPos", "SendException"};
    const std::string a = "script(\"my_own\", function* (p) {";
    expect(tok_at(a, find(a, "script"), words) == st::Tok::kIdentifier, "colour: script( itself is a plain name");
    expect(tok_at(a, find(a, "my_own"), words) == st::Tok::kScriptName, "colour: script(\"<name>\"'s string is a script name");
    expect(tok_at(a, find(a, "function*") + 8, words) == st::Tok::kKeyword, "colour: function* (its star too) is a keyword");
    const std::string b = "    yield* Wait(1, N.seconds);";
    expect(tok_at(b, find(b, "yield*") + 5, words) == st::Tok::kKeyword, "colour: yield* is a keyword");
    expect(tok_at(b, find(b, "Wait"), words) == st::Tok::kCommand, "colour: a bound command");
    expect(tok_at(b, find(b, "1"), words) == st::Tok::kNumber, "colour: a number");
    expect(tok_at(b, find(b, "N.seconds"), words) == st::Tok::kNodeName && tok_at(b, find(b, "seconds") + 3, words) == st::Tok::kNodeName,
           "colour: N.<name> whole is a node name");
    const std::string c = "    yield* Wiat(1); // Wait here";
    expect(tok_at(c, find(c, "Wiat"), words) == st::Tok::kIdentifier, "colour: a name the file doesn't bind isn't a command");
    expect(tok_at(c, find(c, "Wait here"), words) == st::Tok::kComment, "colour: a // comment to the line's end");
    const std::string d = "    yield* on(N.TRG_Apple).Obj_MoveToRelPos(vec(0, 60, 0), { Speed: f(20) });";
    expect(tok_at(d, find(d, "Obj_MoveToRelPos"), words) == st::Tok::kCommand, "colour: a game command after a dot (a member)");
    const std::string e = "    const s = \"say \\\"Wait\\\" now\"; const t = 'Wait';";
    expect(tok_at(e, find(e, "Wait"), words) == st::Tok::kString, "colour: a string with escaped quotes stays a string");
    expect(tok_at(e, find(e, "'Wait'") + 1, words) == st::Tok::kString, "colour: a single-quoted string");
    expect(tok_at(e, find(e, "const"), words) == st::Tok::kKeyword, "colour: const is a keyword");
    // Over lines: a template literal and a block comment carry on.
    st::LineState state = st::LineState::kCode;
    st::colour_line("const t = `one ${x}", words, &state);
    expect(state == st::LineState::kTemplate, "colour: an open template carries to the next line");
    expect(tok_at("Wait two` + Wait", 0, words, state) == st::Tok::kTemplate, "colour: the next line is template up to its `");
    expect(tok_at("Wait two` + Wait", 12, words, state) == st::Tok::kCommand, "colour: after the template's end, code again");
    state = st::LineState::kCode;
    st::colour_line("x = 1; /* a note", words, &state);
    expect(state == st::LineState::kBlockComment, "colour: an open /* comment carries to the next line");
    expect(tok_at("still Wait */ Wait", 6, words, state) == st::Tok::kComment, "colour: inside the block comment");
    expect(tok_at("still Wait */ Wait", 14, words, state) == st::Tok::kCommand, "colour: after */ code again");
    // UTF-8: columns are code points.
    const std::string f = "    yield* create_panel_message({ text: \"N\xC3\xA4h\" }); Wait";
    expect(tok_at(f, st::to_u32(f).size() - 1, words) == st::Tok::kCommand, "colour: columns in code points after UTF-8 text");
}

const char* kFile = "// Edited level 1234ABCD: this level's scripts.\n"
                    "import { script, on, cmd, N, vec, f, s } from \"qb\";\n"
                    "const { Wait, GoalManager_ActivateGoal } = cmd; // (the commands your own scripts call)\n"
                    "\n"
                    "script(\"my_own\", function* (p) {\n"
                    "    yield* Wait(1, N.seconds);\n"
                    "});\n"
                    "\n"
                    "// editor:begin commands editor #00000000\n"
                    "const { SendException, Obj_SetInnerRadius } = cmd;\n"
                    "// editor:end commands editor\n";

void check_bindings()
{
    const std::set<std::string> bound = st::bound_names(kFile);
    expect(bound == std::set<std::string>{"Wait", "GoalManager_ActivateGoal", "SendException", "Obj_SetInnerRadius"},
           "bindings: every name of every cmd line");
    expect(st::bound_names("const { A, B: C,\n  D } = cmd;\nconst { E } = other;\n// const { F } = cmd;\n") ==
               std::set<std::string>{"A", "C", "D"},
           "bindings: over lines, a rename binds its local name, not another object's or a comment's");
    st::Edit edit;
    expect(!st::add_binding(kFile, "Wait", &edit), "bindings: a bound name isn't added again");
    expect(st::own_bound_names(kFile) == std::set<std::string>{"Wait", "GoalManager_ActivateGoal"},
           "bindings: the file's own lines' names - not the commands region's");
    expect(st::add_binding(kFile, "SendException", &edit) && edit.line == 2,
           "bindings: a name only the commands region binds is bound on the file's own line too (the region drops it once no block calls it)");
    expect(st::add_binding(kFile, "Obj_PlayAnim", &edit), "bindings: a new one added");
    const std::string added = st::apply_edit(kFile, edit);
    expect(added.find("const { Wait, GoalManager_ActivateGoal, Obj_PlayAnim } = cmd; // (the commands") != std::string::npos,
           "bindings: on the file's own line, at its end, the comment after it kept");
    expect(added.find("const { SendException, Obj_SetInnerRadius } = cmd;\n") != std::string::npos && edit.line == 2,
           "bindings: never inside an editor region");
    const std::string none = "import { script, cmd } from \"qb\";\nscript(\"a\", function* (p) {\n});\n";
    expect(st::add_binding(none, "Wait", &edit) && edit.line == 1 && edit.column == 0,
           "bindings: no line of its own: a new line after the import");
    expect(st::apply_edit(none, edit) == "import { script, cmd } from \"qb\";\nconst { Wait } = cmd;\nscript(\"a\", function* (p) {\n});\n",
           "bindings: the new line's text");
    const std::string empty = "import { cmd } from \"qb\";\nconst { } = cmd;\n";
    expect(st::add_binding(empty, "Wait", &edit) && st::apply_edit(empty, edit) == "import { cmd } from \"qb\";\nconst { Wait } = cmd;\n",
           "bindings: an empty line gets its first name");
    const std::string trailing = "import { cmd } from \"qb\";\nconst {\n    Wait,\n} = cmd;\n";
    expect(st::add_binding(trailing, "Block", &edit) && st::apply_edit(trailing, edit).find("    Wait, Block\n} = cmd;") != std::string::npos,
           "bindings: after a trailing comma no second comma");
}

void check_completion()
{
    st::Typed typed = st::typed_at("    yield* Wa", 13);
    expect(typed.where == st::Where::kCommand && typed.prefix == "Wa" && typed.start == 11, "complete: a bare command being typed");
    typed = st::typed_at("    yield* on(N.TRG_Apple).Obj_Mo", 33);
    expect(typed.where == st::Where::kMember && typed.prefix == "Obj_Mo", "complete: a member after on(...).");
    typed = st::typed_at("    yield* cmd.Wa", 17);
    expect(typed.where == st::Where::kMember, "complete: a member after cmd.");
    typed = st::typed_at("    yield* SendException(N.ED_W", 31);
    expect(typed.where == st::Where::kNode && typed.prefix == "ED_W" && typed.start == 27, "complete: a node after N.");
    typed = st::typed_at("    yield* Wait(1, N.", 21);
    expect(typed.where == st::Where::kNode && typed.prefix.empty(), "complete: N. with nothing typed yet");
    expect(st::typed_at("    const x = p.spe", 19).where == st::Where::kNone, "complete: nothing after another object's dot");
    expect(st::typed_at("    say(\"Wa", 11).where == st::Where::kNone, "complete: nothing in an open string");
    expect(st::typed_at("    // Wa", 9).where == st::Where::kNone, "complete: nothing in a comment");
    expect(st::typed_at("    x = \"a\" + Wa", 16).where == st::Where::kCommand, "complete: after a closed string, code again");
    expect(st::typed_at("    x = 12", 10).where == st::Where::kNone, "complete: nothing in a number");

    const std::map<std::string, std::string> hints =
        st::parse_command_hints("// Generated by tools/qbjs/types.ts\n"
                                "/** C function. Seen run 3 times: waited 3. */\n"
                                "export declare function Wait(...unnamed: QbArray<Int | Float | Name>): Command;\n"
                                "export declare function SendException(args?: { name?: Name }, ...unnamed: QbArray<Name>): Command;\n"
                                "export type Int = number;\n");
    expect(hints.size() == 2 && hints.at("Wait") == "(...unnamed: QbArray<Int | Float | Name>)" &&
               hints.at("SendException") == "(args?: { name?: Name }, ...unnamed: QbArray<Name>)",
           "complete: a commands.d.ts's parameters as hints");
    st::Sources sources;
    sources.commands = {"WaitForEvent", "Wait", "SendException", "Obj_WaitMove", "KillSpawnedScript"};
    sources.scripts = {"wait_here", "my_own"};
    sources.nodes = {"TRG_Ped_Soldier", "ED_Word"};
    sources.bound = {"Wait"};
    sources.hints = &hints;
    std::vector<st::Item> items = st::complete(st::typed_at("    yield* Wai", 14), sources, 10);
    std::string order;
    for (const st::Item& item : items) {
        order += item.label + (item.needs_binding ? "+" : "") + " ";
    }
    expect(order == "Wait WaitForEvent+ wait_here+ Obj_WaitMove+ ", "complete: same-case prefix first, then any case, then inside; bindings marked: " + order);
    expect(!items.empty() && items.front().hint == "(...unnamed: QbArray<Int | Float | Name>)", "complete: a command's hint");
    items = st::complete(st::typed_at("    yield* on(N.x).Wa", 21), sources, 10);
    expect(!items.empty() && !items.front().needs_binding &&
               std::ranges::none_of(items, [](const st::Item& item) { return item.kind == st::ItemKind::kScript; }),
           "complete: members are commands only, no binding");
    items = st::complete(st::typed_at("    yield* SendException(N.", 27), sources, 10);
    expect(items.size() == 4 && items.front().kind == st::ItemKind::kNode && items.back().kind == st::ItemKind::kScript,
           "complete: after N. the level's nodes, then the file's scripts");
    expect(st::complete(st::typed_at("    yield* Wa", 13), sources, 1).size() == 1, "complete: at most the limit");
}

void check_regions()
{
    const std::string block = "// TRG_Ped_Soldier: Skater Comes Near\nscript(\"ed_block01\", function* (p) {\n});\n";
    const std::string file = "header\n" + std::string("// editor:begin block ed_block01 #") + [&] {
        std::array<char, 16> hash{};
        std::snprintf(hash.data(), hash.size(), "%08x", sr::text_hash(block));
        return std::string(hash.data());
    }() + "\n" + block + "// editor:end block ed_block01\n" + "// editor:begin goal ed_goal01 #00000001\nscript(\"x\", function* (p) {\n});\n// editor:end goal ed_goal01\n";
    const std::vector<sr::FileRegion> regions = sr::file_regions(file);
    expect(regions.size() == 2, "regions: both found");
    if (regions.size() == 2) {
        expect(regions.at(0).begin_line == 2 && regions.at(0).end_line == 6 && !regions.at(0).by_hand &&
                   regions.at(0).label == "TRG_Ped_Soldier: Skater Comes Near",
               "regions: a block's lines, as written, its label from its first comment");
        expect(regions.at(1).begin_line == 7 && regions.at(1).end_line == 10 && regions.at(1).by_hand &&
                   regions.at(1).label == "goal ed_goal01",
               "regions: one whose body doesn't hash to its marker is edited by hand; no comment: its kind and key");
    }
    std::string cut = file;
    expect(sr::drop_region(&cut, "goal ed_goal01") && cut.find("ed_goal01") == std::string::npos && cut.find("ed_block01") != std::string::npos,
           "regions: Write Again's cut takes that region alone");
    expect(!sr::drop_region(&cut, "goal ed_goal09"), "regions: no such region, nothing cut");
    expect(st::line_in("my_loop, line 37") == 37 && st::line_in("nothing") == 0, "regions: a problem's line");
}

void check_draft()
{
    expect(st::on_disk("a", "a", "a") == st::OnDisk::kSame, "draft: the disk as the panel had it - nothing");
    expect(st::on_disk("a", "a", "b") == st::OnDisk::kReload, "draft: no draft, the disk changed - reload");
    expect(st::on_disk("a", "b", "b") == st::OnDisk::kReload, "draft: the draft is what's on disk - reload (nothing lost)");
    expect(st::on_disk("a", "mine", "b") == st::OnDisk::kAsk, "draft: a draft and another disk - asked, never chosen");
    expect(st::on_disk("b", "mine", "b") == st::OnDisk::kSame, "draft: after Keep Mine (base moved to the disk's) - not asked again");
    // The editor writes a region while a draft is open: the same merge into both.
    const std::string header = sr::file_header("Edited level 1");
    const std::vector<sr::Region> before = {{.kind = "block", .key = "ed_block01", .body = "script(\"ed_block01\", function* (p) {\n});\n"}};
    const std::vector<sr::Region> after = {{.kind = "block", .key = "ed_block01", .body = "script(\"ed_block01\", function* (p) {\n    yield* Wait(1);\n});\n"}};
    const sr::Merged disk = sr::merge_file({}, before, header);
    std::string draft = disk.text;
    draft.insert(draft.find("\n\n") + 2, "script(\"mine\", function* (p) {\n});\n");
    const sr::Merged disk2 = sr::merge_file(disk.text, after, header);
    const sr::Merged draft2 = sr::merge_file(draft, after, header);
    expect(disk2.ok && draft2.ok && draft2.text.find("script(\"mine\"") != std::string::npos &&
               draft2.text.find("    yield* Wait(1);\n") != std::string::npos,
           "draft: a region write folded into the draft keeps the draft's own script and brings the new block");
    expect(st::on_disk(disk2.text, draft2.text, disk2.text) == st::OnDisk::kSame,
           "draft: base moved to the disk's new text - the fold isn't asked about");
    const st::LineChange change = st::line_change("a\nb\nc\nd\n", "a\nb\nX\nY\nd\n");
    expect(change.line == 2 && change.old_lines == 1 && change.text == "X\nY\n", "draft: the lines a change replaces, the rest kept");
    expect(st::line_change("a\nb\n", "a\nb\n").same, "draft: no change");
    const st::LineChange end = st::line_change("a\nb", "a\nb\nc\n");
    expect(end.line == 1 && end.old_lines == 1 && end.text == "b\nc\n", "draft: a last line without its end");
}

} // namespace

int script_text_checks()
{
    check_colouring();
    check_bindings();
    check_completion();
    check_regions();
    check_draft();
    std::printf("script panel rules: %d checks, %d failed\n", g_checked, g_failed);
    return g_failed;
}
