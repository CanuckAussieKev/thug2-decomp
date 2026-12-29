// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the level editor's script file in Q (round QEDIT -
// NeverScript's text, docs/q-editing.md), offline:
//   - the regions written in Q: the same blocks and goals as the TypeScript sample, as NeverScript writes them (no
//     commands region; `obj:Command`, `key=value`, `if ! Command`, floats with their point, vectors in brackets);
//   - the scripts a Q file defines, its endless loops, NeverScript's fault line read;
//   - the other language made again (regenerate): every region round the definitions it holds, marked as written or as
//     edited by hand as the source had it, the modder's own scripts outside them, a TypeScript file's bindings;
//   - Q's colours: keywords, strings, numbers, comments, commands, script and node names, parameters.
// Run from editor_check.cpp's main (q_checks()); `--sample-q` prints the Q sample (tools/editor_q.test.ts compiles it
// with NeverScript and checks it gives the TypeScript sample's program).

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "editor/level_editor_script_rules.h"
#include "editor/level_editor_script_text.h"

namespace sr = frontend::level_editor::script_rules;
namespace st = frontend::level_editor::script_text;

std::vector<sr::Region> sample_regions(sr::Lang lang); // script_checks.cpp

namespace {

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

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string q_sample()
{
    return sr::merge_file("", sample_regions(sr::Lang::kQ), sr::file_header("Sample", sr::Lang::kQ)).text;
}

void check_q_regions()
{
    const std::string q = q_sample();
    expect(!has(q, "editor:begin commands") && !has(q, "import ") && !has(q, "yield*") && !has(q, "N."),
           "a Q file has no TypeScript: no commands region, no import, no yield*, no N.");
    expect(has(q, "script ed_block01 {\n") && has(q, "    Obj_PlayAnim Anim=Seal_Wave\n"),
           "a block's script in Q: `script name {`, its steps as `Command key=value`");
    expect(has(q, "    Fish01:Obj_MoveToRelPos (0.0, 50.0, 0.0) Speed=20.0\n"),
           "another object's command: `obj:Command`, a vector in brackets, a float with its point");
    expect(has(q, "    Seal01:Obj_SetObjectException Ex=ObjectInRadius Scr=ed_block01\n"), "the setup's handlers on their objects");
    expect(has(q, "    if ! GoalManager_HasWonGoal name=ed_goal01 {\n"), "a goal's end in Q: `if ! Command`");
    expect(has(q, "    GoalManager_AddGoal name=ed_goal01 params={\n        goal_counter_genericParams\n"),
           "a goal's add: its parameters' structure over lines, the type's global first");
    expect(has(q, "        edited_goal\n"), "a goal's flags as plain names");
    const std::vector<std::string> names = sr::script_names(q, sr::Lang::kQ);
    expect(names.size() > 10 && names.front() == "ed_block01", "the scripts a Q file defines, in order");
    const std::vector<std::string> ts_names = sr::script_names(sr::merge_file("", sample_regions(sr::Lang::kTs), sr::file_header("Sample")).text);
    expect(names == ts_names, "the Q file defines the same scripts as the TypeScript one");
}

void check_q_loops()
{
    const auto is_command = [](const std::string& name) { return name == "Foo" || name == "Bar"; };
    const std::string text = "script a {\n    while {\n        Foo\n    }\n}\n"
                             "script b {\n    while {\n        Wait 1 gameframe\n    }\n}\n"
                             "script c {\n    while {\n        Foo\n    } 5\n}\n"
                             "script d {\n    while {\n        if Foo {\n            break\n        }\n    }\n}\n"
                             "script e {\n    while {\n        ed_other\n    }\n}\n"
                             "script f {\n    while {\n        x = 1\n        obj:Bar\n    }\n}\n";
    const std::vector<std::string> loops = sr::endless_loops(text, is_command, sr::Lang::kQ);
    expect(loops == std::vector<std::string>{"a, line 2", "f, line 29"},
           "Q's endless loops: a while with no count, no break, no wait, no script called" +
               (loops.empty() ? std::string() : " (found " + loops.front() + (loops.size() > 1 ? ", " + loops.back() : "") + ")"));
}

void check_q_faults()
{
    int line = 0;
    std::string message;
    expect(sr::parse_fault("ERROR C:/x/draft.ns(line 3) - Incomplete assignment\n", &line, &message) && line == 3 &&
               message == "Incomplete assignment",
           "NeverScript's fault: its line and message");
    line = 0;
    expect(sr::parse_fault("QFault: C:/x/Lvl.editor.ns:12: Unexpected token\n", &line, &message) && line == 12 &&
               message == "Unexpected token",
           "q_text.ts's fault: <file>.ns:<line>: <message>");
}

void check_regenerate()
{
    // A Q file with a block region as written, a goal region edited by hand and a script of the modder's own.
    const std::vector<sr::Region> regions = sample_regions(sr::Lang::kQ);
    sr::Merged merged = sr::merge_file("", regions, sr::file_header("Sample", sr::Lang::kQ));
    std::string q = merged.text + "\nscript my_own {\n    Wait 1 gameframe\n    ed_block01\n}\n";
    const std::size_t edit = q.find("    Obj_PlaySound Splash\n");
    q.insert(edit, "    Obj_PlaySound Splash\n");
    // The TypeScript the .qb gives, plain (as tools/qbjs/q_text.ts makes it: definitions in order, nothing round them).
    const std::string plain = "import { script, on, cmd, N, vec, f, s } from \"qb\";\n"
                              "const { Obj_PlayAnim, Obj_PlaySound, Wait } = cmd;\n\n"
                              "script(\"ed_block01\", function* (p) {\n    yield* Obj_PlayAnim({ Anim: N.Seal_Wave });\n});\n\n"
                              "script(\"ed_block02\", function* (p) {\n    yield* Obj_PlaySound(N.Splash);\n    yield* Obj_PlaySound(N.Splash);\n});\n\n"
                              "script(\"my_own\", function* (p) {\n    yield* Wait(1, N.gameframe);\n    yield* ed_block01();\n});\n";
    const std::string ts = sr::regenerate(q, sr::Lang::kQ, plain, sr::Lang::kTs, "Sample");
    // (the regions read back: block01 as written, block02 by hand, the modder's script outside them)
    const std::vector<sr::FileRegion> found = sr::file_regions(ts);
    bool block01_clean = false;
    bool block02_hand = false;
    for (const sr::FileRegion& region : found) {
        if (region.key == "ed_block01") {
            block01_clean = !region.by_hand;
        }
        if (region.key == "ed_block02") {
            block02_hand = region.by_hand;
        }
    }
    expect(block01_clean && block02_hand, "regenerated regions: one as written, one edited by hand as in the source");
    expect(has(ts, "// editor:begin block ed_block01 ") && has(ts, "// Seal01: Skater Comes Near\nscript(\"ed_block01\""),
           "a regenerated region keeps its label line");
    const std::size_t own = ts.find("script(\"my_own\"");
    const std::size_t last_end = ts.rfind("// editor:end");
    expect(own != std::string::npos && own > last_end, "the modder's own script outside the regions, in its place");
    expect(has(ts, "const { Wait } = cmd; // (the commands your own scripts call)") && has(ts, "// editor:begin commands editor "),
           "a regenerated TypeScript file: its own line binds what the modder's scripts call, the commands region the rest");
    expect(!has(ts, "ed_goal01_add"), "a region whose definitions the .qb no longer has isn't written (the editor writes it again)");
}

// The colour of each word of a line, as "word=kind" pairs.
std::string colours(std::string_view line, const st::Words& words)
{
    st::LineState state = st::LineState::kCode;
    std::string out;
    for (const st::Span& span : st::colour_line(line, words, &state, sr::Lang::kQ)) {
        if (span.tok == st::Tok::kSpace) {
            continue;
        }
        const std::string text(line.substr(span.from, span.length)); // (ASCII: code points are bytes)
        const char* kind = span.tok == st::Tok::kKeyword      ? "key"
                           : span.tok == st::Tok::kString     ? "str"
                           : span.tok == st::Tok::kNumber     ? "num"
                           : span.tok == st::Tok::kComment    ? "com"
                           : span.tok == st::Tok::kCommand    ? "cmd"
                           : span.tok == st::Tok::kScriptName ? "scr"
                           : span.tok == st::Tok::kNodeName   ? "node"
                           : span.tok == st::Tok::kIdentifier ? "id"
                                                              : "p";
        out += (out.empty() ? "" : " ") + text + "=" + kind;
    }
    return out;
}

void check_q_colours()
{
    st::Words words;
    words.nodes = {"seal01"};
    words.scripts = {"ed_block01"};
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"script ed_block01 {", "script=key ed_block01=scr {=p"},
        {"    Obj_PlayAnim Anim=Seal_Wave Cycle", "Obj_PlayAnim=cmd Anim=id ==p Seal_Wave=id Cycle=id"},
        {"    Seal01:Obj_MoveToRelPos (0.0, 50.0, 0.0) Speed=20.0",
         "Seal01=node :=p Obj_MoveToRelPos=cmd (=p 0.0=num ,=p 50.0=num ,=p 0.0=num )=p Speed=id ==p 20.0=num"},
        {"    if ! GoalManager_HasWonGoal name=ed_goal01 {", "if=key !=p GoalManager_HasWonGoal=cmd name=id ==p ed_goal01=id {=p"},
        {"    create_panel_message text=\"Nice one!\" time=2500 // said", "create_panel_message=cmd text=id ==p \"Nice one!\"=str time=id ==p 2500=num // said=com"},
        {"    ed_block01 speed=<speed>", "ed_block01=scr speed=id ==p <speed>=id"},
        {"    x = (<x> -1)", "x=id ==p (=p <x>=id -1=num )=p"},
        {"    x = #0x1234abcd", "x=id ==p #0x1234abcd=num"},
    };
    for (const auto& [line, want] : cases) {
        const std::string got = colours(line, words);
        expect(got == want, "Q colours: " + line + (got == want ? "" : "  -> " + got));
    }
}

// (the shared cases: tools/vscode-neverscript/colours.txt - the TextMate grammar's test reads it too)
std::string described(std::string_view line, const st::Words& words, st::LineState* state)
{
    std::string out;
    for (const st::Span& span : st::colour_line(line, words, state, sr::Lang::kQ)) {
        const char* kind = span.tok == st::Tok::kKeyword      ? "key"
                           : span.tok == st::Tok::kString     ? "str"
                           : span.tok == st::Tok::kNumber     ? "num"
                           : span.tok == st::Tok::kComment    ? "com"
                           : span.tok == st::Tok::kCommand    ? "cmd"
                           : span.tok == st::Tok::kScriptName ? "scr"
                           : span.tok == st::Tok::kNodeName   ? "node"
                                                              : nullptr;
        if (kind == nullptr) {
            continue;
        }
        std::string text(line.substr(span.from, span.length)); // (ASCII)
        const std::size_t first = text.find_first_not_of(' ');
        text = first == std::string::npos ? std::string() : text.substr(first, text.find_last_not_of(' ') - first + 1);
        const bool whole = span.tok == st::Tok::kString || span.tok == st::Tok::kComment;
        std::string word;
        std::istringstream pieces(text);
        if (whole) {
            for (char& c : text) {
                if (c == ' ') {
                    c = '\x01';
                }
            }
            std::string shown_text;
            for (const char c : text) {
                shown_text += c == '\x01' ? std::string("\xC2\xB7") : std::string(1, c); // (a space as "·")
            }
            out += (out.empty() ? "" : " ") + shown_text + "=" + kind;
            continue;
        }
        while (pieces >> word) {
            out += (out.empty() ? "" : " ") + word + "=" + kind;
        }
    }
    return out;
}

void check_shared_colours()
{
    std::ifstream in(std::string(THUG2_EDITOR_CHECK_DIR) + "/../../../tools/vscode-neverscript/colours.txt", std::ios::binary);
    std::stringstream whole;
    whole << in.rdbuf();
    std::string text = whole.str();
    std::erase(text, '\r');
    std::vector<std::pair<std::string, std::string>> cases;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        const std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        if (line.empty() || line.starts_with("#")) {
            continue;
        }
        if (line.starts_with("=> ") && !cases.empty()) {
            cases.back().second = line.substr(3);
        } else {
            cases.emplace_back(line, std::string());
        }
    }
    expect(cases.size() > 15, "Q colours: tools/vscode-neverscript/colours.txt read (" + std::to_string(cases.size()) + " cases)");
    st::Words words;
    words.nodes = {"seal01", "fish01"}; // (the objects before ':', the level's nodes to the panel)
    st::LineState state = st::LineState::kCode;
    for (const auto& [line, want] : cases) {
        const std::string got = described(line, words, &state);
        expect(got == want, "Q colours as the grammar's: " + line + (got == want ? "" : "  -> " + got));
    }
}

void check_q_typed()
{
    const auto where = [](std::string_view line) { return st::typed_at(line, static_cast<int>(line.size()), sr::Lang::kQ).where; };
    expect(where("    Obj_Play") == st::Where::kCommand, "Q typing: a statement's first word completes a command");
    expect(where("    Seal01:Obj_Play") == st::Where::kMember, "Q typing: after obj: a member");
    expect(where("    Obj_PlayAnim Anim=Seal") == st::Where::kNode, "Q typing: after = a value");
    expect(where("    x = \"Seal") == st::Where::kNone, "Q typing: in a string nothing");
    expect(where("    x = <spe") == st::Where::kNone, "Q typing: a parameter nothing");
    expect(where("script ed_bl") == st::Where::kNone, "Q typing: a new script's name nothing");
    expect(st::inside_at("x = 1 // a co", 0, 13, sr::Lang::kQ) == st::Inside::kComment, "Q: inside a comment");
}

} // namespace

int q_checks()
{
    check_q_regions();
    check_q_loops();
    check_q_faults();
    check_regenerate();
    check_q_colours();
    check_shared_colours();
    check_q_typed();
    std::printf("q script rules: %d checks, %d failed\n", g_checked, g_failed);
    return g_failed;
}
