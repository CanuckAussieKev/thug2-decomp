// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the Script panel's typing (round EDTYPING;
// editor/level_editor_script_editor.h) driven as a keyboard drives it - the panel's own widget code (ScriptEditor, the
// completion list, script_editor::frame) in a Dear ImGui context with no renderer, keys and characters fed frame by
// frame, the clipboard the check's own. The cases are typing_corpus.txt beside this file: what a VS Code user presses
// for each form of the script language (docs/qb-ts.md) and the edits one makes, with the text that must come out -
// exactly - and where the cursor must be. tools/editor_typing.test.ts compiles every case's text with the editor's
// compiler (the root's npm test), so what typing gives is also a file that compiles.
//   typing_corpus.txt: `=== header` (the text every case starts after, unless `bare`), then `=== case <name>` each with
//   `--- start` (text after the header, `@|@` the cursor; default the end), `--- clipboard`, `--- keys` (its lines
//   joined: characters as typed, `@<key>@` a key - Enter, Tab, BS, Del, Left, Right, Up, Down, Home, End, Esc, PageUp,
//   with C- / S- / A- for Ctrl / Shift / Alt: C-z, C-S-Enter, C-/, C-Space...; `@@` an @), `--- expect` (the text
//   after the header), `--- cursor <line>:<column>` (from 1, as the status line) and `--- options bare nocompile`. A
//   line with # in its first column is a comment; a section's trailing blank lines are dropped.
//   typing_corpus_vscode.txt (round EDTYPING2): an independent VS Code user's cases in the same format, a header of
//   its own; also `--- selected` (the main cursor's selected text at the end; `--- selected` with nothing below it:
//   no selection), `--- clip` (the clipboard at the end), `--- cursors <n>` (how many cursors) and the keys F3,
//   Ins, any letter (C-d, C-l, C-f...), `@wait@` (a frame with no key) and the mouse: `@click <line>:<column>@`,
//   `@dclick ...@` (a double click), `@tclick ...@` (a triple one), with S- / C- as the keys (the place as `--- cursor`
//   gives it; the text not scrolled).
//   typing_corpus_q.txt (round QEDIT): the same in Q (NeverScript's text) - the widget, the completion and the help
//   set to Q as the panel sets them for a .ns.
// Run from editor_check.cpp's main (typing_checks()).

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "editor/level_editor_script_assist.h"
#include "editor/level_editor_script_editor.h"
#include "editor/level_editor_script_text.h"
#include "imgui.h"

namespace {

namespace se = frontend::level_editor::script_editor;
namespace st = frontend::level_editor::script_text;
namespace sa = frontend::level_editor::script_assist;

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
    std::fflush(stdout); // (a case that brings the program down is the one after the last line)
}

// --- the corpus -------------------------------------------------------------------------------------------------------

struct Case {
    std::string name;
    std::string start;     // after the header; @|@ the cursor
    std::string keys;
    std::string expected;  // after the header
    std::string clipboard;
    int cursor_line = 0;   // from 1; 0: not checked
    int cursor_column = 0;
    bool bare = false;     // no header
    std::string selected;  // the main cursor's selection at the end
    bool check_selected = false;
    std::string clip;      // the clipboard at the end
    bool check_clip = false;
    int cursors = 0;       // how many cursors at the end; 0: not checked
    int saves = -1;        // (round EDHINTS) how many times Ctrl+S saved; -1: not checked
};

std::string joined(const std::vector<std::string>& lines, const char* between)
{
    std::vector<std::string> kept = lines;
    while (!kept.empty() && kept.back().empty()) {
        kept.pop_back(); // (a section's trailing blank lines are the file's layout, not its text)
    }
    std::string out;
    for (std::size_t i = 0; i < kept.size(); ++i) {
        out += (i == 0 ? "" : between) + kept.at(i);
    }
    return out;
}

bool read_corpus(const std::string& path, std::string* header, std::vector<Case>* cases)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::stringstream whole;
    whole << in.rdbuf();
    std::string text = whole.str();
    std::erase(text, '\r');
    std::vector<std::string> lines;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t end = text.find('\n', at);
        lines.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) {
            break;
        }
        at = end + 1;
    }
    std::string section;
    std::vector<std::string> body;
    Case* current = nullptr;
    std::vector<std::string> seen; // (the current case's sections: one of each)
    bool twice = false;
    auto flush = [&] {
        if (section == "header") {
            *header = joined(body, "\n") + "\n\n";
        } else if (current != nullptr && section == "start") {
            current->start = joined(body, "\n");
        } else if (current != nullptr && section == "keys") {
            current->keys = joined(body, "");
        } else if (current != nullptr && section == "expect") {
            current->expected = joined(body, "\n");
        } else if (current != nullptr && section == "clipboard") {
            current->clipboard = joined(body, "\n");
        } else if (current != nullptr && section == "selected") {
            current->selected = joined(body, "\n");
            current->check_selected = true;
        } else if (current != nullptr && section == "clip") {
            current->clip = joined(body, "\n");
            current->check_clip = true;
        }
        body.clear();
    };
    for (const std::string& line : lines) {
        if (line.starts_with("=== ") || line.starts_with("--- ")) {
            flush();
            const std::string word = line.substr(4, line.find(' ', 4) == std::string::npos ? std::string::npos : line.find(' ', 4) - 4);
            const std::string rest = line.find(' ', 4) == std::string::npos ? std::string() : line.substr(line.find(' ', 4) + 1);
            section = word;
            if (current != nullptr && line.starts_with("--- ")) {
                twice = twice || std::ranges::find(seen, word) != seen.end();
                seen.push_back(word);
            }
            if (line.starts_with("=== ") && word == "case") {
                seen.clear();
                cases->push_back({});
                current = &cases->back();
                current->name = rest;
            } else if (current != nullptr && word == "cursor") {
                const std::size_t colon = rest.find(':');
                current->cursor_line = std::atoi(rest.c_str());
                current->cursor_column = colon == std::string::npos ? 0 : std::atoi(rest.c_str() + colon + 1);
            } else if (current != nullptr && word == "cursors") {
                current->cursors = std::atoi(rest.c_str());
            } else if (current != nullptr && word == "saves") {
                current->saves = std::atoi(rest.c_str());
            } else if (current != nullptr && word == "options") {
                current->bare = rest.find("bare") != std::string::npos;
            }
            continue;
        }
        if (section.empty() || line.starts_with("#")) {
            continue; // (the corpus's comments: a # in the first column, anywhere)
        }
        body.push_back(line);
    }
    flush();
    return !twice; // (a section given twice in a case: the corpus is wrong)
}

// --- the keyboard -----------------------------------------------------------------------------------------------------

// (round EDHINTS) the facts the help checks know: a member function, a C function that waits, a script of the game
// and one of a level - script_facts.ts's form.
// (round EDOCS) with the documentation's lines (facts version 2): Obj_MoveToNode's (high), Wait's (medium) and Add, a
// name the game's scripts call that nothing defines.
constexpr const char* kFacts =
    "thug2-decomp script facts 2\n"
    "key\tcheck\n"
    "command\tAdd\tother\tno\t1\t\t\n"
    "doc\tNot a command of this game: calling it does nothing (a warning is logged; false in an if).\thigh\tmissing\tsrc/script_qb/cscript_exec.cpp:418\n"
    "notes\tNo script of this name is in the game's loaded script files and the engine has no handler.\n"
    "command\tObj_MoveToNode\tmember\tno\t2378\t\tmotion;skatercorephysics\n"
    "doc\tMoves the object in a straight line to a node.\thigh\t\tsrc/engine/objects/motion_component.cpp:192\n"
    "waitsdoc\tNo - use Obj_WaitMove.\n"
    "flagdoc\tOrient\tWhen put there at once (no Speed, no time): take the node's angles.\n"
    "field\tname\tname 2021\t2378\t\t0\tThe node.\n"
    "field\tSpeed\tint 817, float 24\t877\t\t0\tSpeed in mph.\n"
    "flag\tOrient\t363\n"
    "command\tWait\tcfunc\tyes\t25385\t\t\n"
    "doc\tPauses the script.\tmedium\t\tsrc/engine/script/script_cfuncs.cpp:397\n"
    "waitsdoc\tYes.\n"
    "valuedoc\tDuration (unnamed number, default 0): milliseconds unless a unit flag is given.\n"
    "flagdoc\tSeconds\tSeconds.\n"
    "flagdoc\tframes\tFrames of 1/60 s (16.67 ms each).\n"
    "value\tint 16044, float 7412\n"
    "flag\tSeconds\t9402\n"
    "flag\tframes\t3745\n"
    "command\tgame_helper\tscript\tmaybe\t12\tscripts\\game\\helpers.qb\t\n"
    "field\tspeed\tint 3\t3\t10\t1\n"
    "field\tquiet\t\t0\t(flag)\t0\n"
    "command\tlevel_helper\tscript\tno\t1\tlevels\\nj\\nj.qb;thug2-decomp-thug1\\levels\\nj\\nj.qb\t\n";

struct Harness {
    se::ScriptEditor editor;
    se::Completion completion;
    // (round EDHINTS) the help, as the panel gives it
    sa::Facts facts;
    sa::TsSyntax syntax;
    sa::QSyntax q_syntax; // (round QEDIT)
    st::Lang lang = st::Lang::kTs;
    sa::Knowledge knowledge;
    se::Assist assist;
    bool level_loaded = false;
    int saves = 0;
    bool focused = false;
    bool text_focused = false;
    std::string clipboard;
    ImGuiContext* context = nullptr;
    ImVec2 text_origin;  // where the text widget starts on the screen
    int first_line = 0;  // the header's lines (the mouse's places count from the case's text)

    Harness()
    {
        context = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(1280.0F, 720.0F);
        io.DeltaTime = 1.0F / 60.0F;
        io.ConfigInputTrickleEventQueue = false; // (each event in the frame it is given in: a key after a click isn't late)
        io.Fonts->AddFontDefault();
        unsigned char* pixels = nullptr;
        int width = 0;
        int height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        io.Fonts->SetTexID(static_cast<ImTextureID>(1));
        ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        platform.Platform_ClipboardUserData = this;
        platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
            return static_cast<Harness*>(ImGui::GetPlatformIO().Platform_ClipboardUserData)->clipboard.c_str();
        };
        platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
            static_cast<Harness*>(ImGui::GetPlatformIO().Platform_ClipboardUserData)->clipboard = text != nullptr ? text : "";
        };
        editor.set_up();
        // (what completes a word: a few of the game's commands, the file's own bindings, a level's nodes)
        completion.sources = [this](const st::Typed& /*typed*/, bool /*fresh*/) {
            st::Sources sources;
            sources.commands = {"Wait", "WaitForEvent", "Obj_MoveToNode", "Obj_WaitMove", "SendException", "create_panel_message",
                                "PlaySound", "IsAlive", "KillSpawnedScript", "SpawnScript", "GoalManager_HasWonGoal",
                                "Obj_PlayAnim", "Obj_SetInnerRadius"};
            sources.nodes = {"Ped01", "Path01", "Path02", "Fish01", "ED_FishGo", "TRG_Ped_Soldier"};
            if (lang == st::Lang::kTs) {
                sources.bound = st::own_bound_names(editor.GetText());
            }
            sources.binds = lang == st::Lang::kTs;
            sources.lang = lang;
            return sources;
        };
        sa::parse_facts(kFacts, &facts);
        knowledge.facts = &facts;
        knowledge.node_info = [](const std::string& node) { return node == "Ped01" ? std::string("A node of this level - class Pedestrian") : std::string(); };
        knowledge.loaded = [this](const std::string& /*name*/) { return level_loaded; };
        knowledge.member = [](const std::string& name) { return sa::lower(name) == "obj_shadowoff"; };
        assist.syntax = &syntax;
        assist.knowledge = [this]() -> const sa::Knowledge& {
            knowledge.own = assist.syntax->file_scripts(editor.GetText());
            return knowledge;
        };
    }
    // (round QEDIT) the language typed in, as the panel sets it (script_panel set_lang)
    void use_lang(st::Lang which)
    {
        lang = which;
        editor.set_lang(which);
        assist.syntax = which == st::Lang::kQ ? static_cast<const sa::Syntax*>(&q_syntax) : &syntax;
        se::close_help(&assist);
        se::close_list(&completion);
    }
    ~Harness() { ImGui::DestroyContext(context); }
    Harness(const Harness&) = delete;
    Harness& operator=(const Harness&) = delete;
    Harness(Harness&&) = delete;
    Harness& operator=(Harness&&) = delete;

    void frame()
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F));
        ImGui::SetNextWindowSize(ImVec2(1200.0F, 700.0F));
        ImGui::Begin("Script###scriptpanel", nullptr, ImGuiWindowFlags_NoSavedSettings);
        text_origin = ImGui::GetCursorScreenPos();
        if (se::save_key(focused)) {
            ++saves; // (the panel saves here: level_editor_script_panel.cpp pane)
        }
        se::frame(&editor, &completion, &assist, "##scripttext", &focused, &text_focused);
        ImGui::End();
        ImGui::Render();
    }

    // The text set and focused, the cursor at `cursor_at` (a byte offset; npos: the end).
    void start(const std::string& text, std::size_t cursor_at)
    {
        editor.set_text(text);
        se::close_list(&completion);
        const std::string before = cursor_at == std::string::npos ? text : text.substr(0, cursor_at);
        int line = 0;
        std::size_t line_start = 0;
        for (std::size_t i = 0; i < before.size(); ++i) {
            if (before.at(i) == '\n') {
                ++line;
                line_start = i + 1;
            }
        }
        const auto index = static_cast<int>(st::to_u32(before.substr(line_start)).size());
        editor.SetFocus();
        for (int i = 0; i < 3; ++i) {
            frame();
        }
        editor.SetCursor(line, editor.column_of(line, index));
        frame();
    }

    void key(ImGuiKey key, bool ctrl, bool shift, bool alt)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
        io.AddKeyEvent(ImGuiMod_Shift, shift);
        io.AddKeyEvent(ImGuiMod_Alt, alt);
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiMod_Alt, false);
        frame();
    }

    // The left button clicked `times` at a place of the text (line and column from 1, after the header).
    void click(int line, int column, int times, bool ctrl, bool shift)
    {
        ImGuiIO& io = ImGui::GetIO();
        const ImVec2 glyph = editor.glyph();
        for (int i = 0; i < 40; ++i) {
            frame(); // (well after the last click: not its double or triple)
        }
        io.AddMousePosEvent(text_origin.x + editor.text_offset() + ((static_cast<float>(column - 1) + 0.3F) * glyph.x),
                            text_origin.y + ((static_cast<float>(first_line + line - 1) + 0.5F) * glyph.y));
        frame();
        io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
        io.AddKeyEvent(ImGuiMod_Shift, shift);
        for (int i = 0; i < times; ++i) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frame();
        }
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        frame();
    }

    void character(char32_t c)
    {
        ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(c));
        frame();
    }

    // (round EDHINTS) A key and its character in one frame with the modifiers held - what a tool posting Ctrl+S
    // gives (`key` ImGuiKey_None: the character alone, as AltGr's).
    void key_char(ImGuiKey key, char32_t c, bool ctrl, bool shift, bool alt)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
        io.AddKeyEvent(ImGuiMod_Shift, shift);
        io.AddKeyEvent(ImGuiMod_Alt, alt);
        if (key != ImGuiKey_None) {
            io.AddKeyEvent(key, true);
        }
        io.AddInputCharacter(static_cast<unsigned int>(c));
        frame();
        if (key != ImGuiKey_None) {
            io.AddKeyEvent(key, false);
        }
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiMod_Alt, false);
        frame();
    }

    // (round EDHINTS) The mouse rested on a place of the text (line and column from 1, after the header) for `frames`.
    void rest_mouse(int line, int column, int frames)
    {
        const ImVec2 glyph = editor.glyph();
        ImGui::GetIO().AddMousePosEvent(text_origin.x + editor.text_offset() + ((static_cast<float>(column - 1) + 0.3F) * glyph.x),
                                        text_origin.y + ((static_cast<float>(first_line + line - 1) + 0.5F) * glyph.y));
        for (int i = 0; i < frames; ++i) {
            frame();
        }
    }
    void mouse_away()
    {
        ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        frame();
    }

    // What a VS Code user presses (the corpus's keys); false: a key the typist doesn't know (`bad`).
    bool type(const std::string& keys, std::string* bad)
    {
        static const std::map<std::string, ImGuiKey> kKeys = {
            {"Enter", ImGuiKey_Enter},   {"Tab", ImGuiKey_Tab},       {"BS", ImGuiKey_Backspace}, {"Del", ImGuiKey_Delete},
            {"Left", ImGuiKey_LeftArrow}, {"Right", ImGuiKey_RightArrow}, {"Up", ImGuiKey_UpArrow}, {"Down", ImGuiKey_DownArrow},
            {"Home", ImGuiKey_Home},     {"End", ImGuiKey_End},       {"Esc", ImGuiKey_Escape},   {"PageUp", ImGuiKey_PageUp},
            {"PageDown", ImGuiKey_PageDown}, {"Space", ImGuiKey_Space}, {"/", ImGuiKey_Slash},    {"[", ImGuiKey_LeftBracket},
            {"]", ImGuiKey_RightBracket}, {"a", ImGuiKey_A},          {"c", ImGuiKey_C},          {"d", ImGuiKey_D},
            {"k", ImGuiKey_K},           {"v", ImGuiKey_V},           {"x", ImGuiKey_X},          {"y", ImGuiKey_Y},
            {"z", ImGuiKey_Z},           {"F3", ImGuiKey_F3},         {"Ins", ImGuiKey_Insert},   {"f", ImGuiKey_F},
            {"g", ImGuiKey_G},           {"h", ImGuiKey_H},           {"l", ImGuiKey_L},          {"s", ImGuiKey_S},
            {"u", ImGuiKey_U},           {"i", ImGuiKey_I},
        };
        const std::u32string all = st::to_u32(keys);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const char32_t c = all.at(i);
            if (c != U'@') {
                character(c);
                continue;
            }
            const std::size_t end = all.find(U'@', i + 1);
            if (end == std::u32string::npos) {
                *bad = "an @ with no end";
                return false;
            }
            std::string name = st::to_utf8(all.substr(i + 1, end - i - 1));
            i = end;
            if (name.empty()) {
                character(U'@');
                continue;
            }
            bool ctrl = false;
            bool shift = false;
            bool alt = false;
            while (name.size() > 2 && name.at(1) == '-') {
                ctrl = ctrl || name.at(0) == 'C';
                shift = shift || name.at(0) == 'S';
                alt = alt || name.at(0) == 'A';
                name = name.substr(2);
            }
            if (name == "wait") {
                frame();
                continue;
            }
            if (name.starts_with("chr ")) { // (round EDHINTS) `@C-chr s@`: the key and its character together; U+XXXX a code point
                const std::string what = name.substr(4);
                const char32_t typed = what.starts_with("U+") ? static_cast<char32_t>(std::strtoul(what.c_str() + 2, nullptr, 16)) : st::to_u32(what).front();
                const auto found = kKeys.find(st::to_utf8(std::u32string(1, typed)));
                key_char(found == kKeys.end() ? ImGuiKey_None : found->second, typed, ctrl, shift, alt);
                continue;
            }
            if (const std::size_t click_at = name.find("click "); click_at != std::string::npos) {
                const std::string place = name.substr(click_at + 6);
                const std::size_t colon = place.find(':');
                const int times = name.starts_with("dclick") ? 2 : (name.starts_with("tclick") ? 3 : 1);
                click(std::atoi(place.c_str()), colon == std::string::npos ? 1 : std::atoi(place.c_str() + colon + 1), times, ctrl, shift);
                continue;
            }
            const auto found = kKeys.find(name);
            if (found == kKeys.end()) {
                *bad = name;
                return false;
            }
            key(found->second, ctrl, shift, alt);
        }
        return true;
    }
};

std::string shown(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        out += c == '\n' ? std::string("\\n\n") : std::string(1, c);
    }
    return out;
}

void run_case(Harness* h, const std::string& header, const Case& c)
{
    const std::string head = c.bare ? std::string() : header;
    std::string start = c.start;
    const std::size_t marker = start.find("@|@");
    if (marker != std::string::npos) {
        start.erase(marker, 3);
    }
    h->clipboard = c.clipboard;
    h->saves = 0;
    h->first_line = static_cast<int>(std::ranges::count(head, '\n'));
    h->start(head + start, marker == std::string::npos ? std::string::npos : head.size() + marker);
    std::string bad;
    if (!h->type(c.keys, &bad)) {
        expect(false, "typing " + c.name + ": no key " + bad);
        return;
    }
    const std::string got = h->editor.GetText();
    const std::string want = head + c.expected;
    const bool same = got == want;
    expect(same, "typing " + c.name);
    if (!same) {
        std::printf("---- wanted:\n%s\n---- got:\n%s\n----\n", shown(want).c_str(), shown(got).c_str());
    }
    if (c.cursor_line > 0) {
        const se::Pos at = h->editor.main_cursor();
        const int line = at.line + 1 - (c.bare ? 0 : static_cast<int>(std::ranges::count(header, '\n')));
        expect(line == c.cursor_line && at.index + 1 == c.cursor_column,
               "typing " + c.name + ": the cursor at " + std::to_string(c.cursor_line) + ":" + std::to_string(c.cursor_column) + " (" +
                   std::to_string(line) + ":" + std::to_string(at.index + 1) + ")");
    }
    if (c.check_selected) {
        std::string selected = h->editor.selected_text();
        while (!selected.empty() && selected.back() == '\n') {
            selected.pop_back(); // (as the section's trailing blank lines)
        }
        expect(selected == c.selected, "typing " + c.name + ": selected \"" + shown(c.selected) + "\" (\"" + shown(selected) + "\")");
    }
    if (c.check_clip) {
        std::string clip = h->clipboard;
        while (!clip.empty() && clip.back() == '\n') {
            clip.pop_back(); // (a section's trailing blank lines are dropped: so are the clipboard's line ends)
        }
        expect(clip == c.clip, "typing " + c.name + ": the clipboard \"" + shown(c.clip) + "\" (\"" + shown(clip) + "\")");
    }
    if (c.saves >= 0) {
        expect(h->saves == c.saves, "typing " + c.name + ": saved " + std::to_string(c.saves) + " times (" + std::to_string(h->saves) + ")");
    }
    if (c.cursors > 0) {
        const auto count = static_cast<int>(h->editor.GetNumberOfCursors());
        expect(count == c.cursors, "typing " + c.name + ": " + std::to_string(c.cursors) + " cursors (" + std::to_string(count) + ")");
    }
}

// The pure rules the typing reads: inside a string or comment, a closer's opener line.
void check_rules()
{
    const std::string text = "x = \"a (b\" + 1; // c \"\n/* d\ne */ f(\n  [g, \"h\n";
    expect(st::inside_at(text, 0, 7) == st::Inside::kString, "typing rules: inside a string");
    expect(st::inside_at(text, 0, 10) == st::Inside::kCode, "typing rules: after a string");
    expect(st::inside_at(text, 0, 20) == st::Inside::kComment, "typing rules: in a line comment");
    expect(st::inside_at(text, 2, 1) == st::Inside::kComment, "typing rules: a block comment carried over a line");
    expect(st::inside_at(text, 2, 6) == st::Inside::kCode, "typing rules: after the block comment");
    expect(st::inside_at(text, 3, 8) == st::Inside::kString, "typing rules: an open string at the line's end");
    expect(st::opener_line(text, 3, 2) == 2, "typing rules: the open ( a line up (the string's ( and the comment's don't count)");
    expect(st::opener_line(text, 3, 6) == 3, "typing rules: the open [ on its own line");
    expect(st::opener_line("{ }\n", 0, 3) == -1, "typing rules: nothing open");
    // words as VS Code's keys see them (round EDTYPING2)
    const std::u32string words = U"    yield* Obj_Wait(1, N.seconds);";
    expect(st::word_right(words, 0) == 9 && st::word_right(words, 9) == 10 && st::word_right(words, 10) == 19,
           "typing rules: Ctrl+Right - a word, a separator before a blank, a name with its underscore");
    expect(st::word_right(words, 19) == 21 && st::word_right(words, 24) == 32 && st::word_right(words, 32) == 34 && st::word_right(words, 34) == 34,
           "typing rules: Ctrl+Right steps over a bracket or a dot standing against the next word, stops after the closers, stays at the end");
    expect(st::word_left(words, 34) == 32 && st::word_left(words, 32) == 25 && st::word_left(words, 25) == 23 && st::word_left(words, 4) == 0,
           "typing rules: Ctrl+Left - the closers, a word's start, over a dot to the name before it, the line's start");
    expect(st::delete_word_left(words, 4) == 0 && st::delete_word_left(words, 11) == 9 && st::delete_word_left(words, 25) == 24,
           "typing rules: Ctrl+Backspace - the blanks alone when two or more, a blank with its word, a dot alone");
    expect(st::delete_word_right(words, 0) == 4 && st::delete_word_right(words, 10) == 19 && st::delete_word_right(words, 13) == 19,
           "typing rules: Ctrl+Delete - the blanks alone, a blank with its word, the rest of a word");
    expect(st::word_at(words, 15) == std::pair<std::size_t, std::size_t>(11, 19) && st::word_at(words, 19) == std::pair<std::size_t, std::size_t>(11, 19) &&
               st::word_at(words, 2).first == st::word_at(words, 2).second,
           "typing rules: the word at a place - inside it, at its end, none in the indentation");
    const st::LineBrackets open = st::line_brackets(U"f(a, \"(\", [1, 2]) // (", 99);
    const st::LineBrackets closing = st::line_brackets(U"    1) + g(", 99);
    expect(open.open == 0 && open.closer == -1 && closing.open == 1 && closing.closer == 5 && st::line_brackets(U"f(a, {", 99).open == 2,
           "typing rules: a line's open brackets and its closer of a line above (strings and comments not counted)");
}

// --- the help (round EDHINTS) ------------------------------------------------------------------------------------------

// (round EDOCS) the documentation in the help: a documented command's hover, signature and completion, a medium entry's
// "not fully checked", a name nothing defines - TypeScript's form and Q's.
bool has_line(const std::vector<std::string>& lines, const std::string& line) { return std::ranges::find(lines, line) != lines.end(); }

void check_doc_help(const Harness& h)
{
    const sa::Facts& facts = h.facts;
    const std::string unsure = "Not fully checked - parts of this may be incomplete or wrong.";
    const sa::CommandFacts& move = facts.commands.at("obj_movetonode");
    expect(move.description == "Moves the object in a straight line to a node." && move.confidence == sa::Confidence::kHigh && !move.missing &&
               move.source == "src/engine/objects/motion_component.cpp:192" && move.waits_doc == "No - use Obj_WaitMove." &&
               move.flag_docs.size() == 1 && move.fields.at(1).description == "Speed in mph.",
           "docs: a command's documentation read - summary, confidence, source, waits, a flag's and a field's text");
    const sa::CommandFacts& wait = facts.commands.at("wait");
    expect(wait.confidence == sa::Confidence::kMedium && wait.value_docs.size() == 1 && wait.flag_docs.size() == 2 && sa::not_fully_checked(wait) == unsure &&
               sa::not_fully_checked(move).empty(),
           "docs: a medium entry is not fully checked, a high one is");
    for (const st::Lang lang : {st::Lang::kTs, st::Lang::kQ}) {
        const bool q = lang == st::Lang::kQ;
        const std::string in = q ? " (Q)" : " (TypeScript)";
        std::size_t bright = 0;
        const std::vector<std::string> told = sa::hover({.kind = sa::WordKind::kCommand, .name = "Obj_MoveToNode"}, h.knowledge, lang, &bright);
        expect(told.size() > 4 && told.at(1) == "Moves the object in a straight line to a node." && bright == 2 && !has_line(told, unsure) &&
                   has_line(told, "  name: name - passed 2378 times") && has_line(told, "      The node.") && has_line(told, "      Speed in mph.") &&
                   has_line(told, "Flags:") && has_line(told, std::string("  ") + (q ? "" : "N.") + "Orient - When put there at once (no Speed, no time): take the node's angles.") &&
                   has_line(told, "Defined in src/engine/objects/motion_component.cpp:192") &&
                   has_line(told, "Member function (motion, skatercorephysics) - Waits: No - use Obj_WaitMove. - the game calls it 2378 times"),
               "docs: a documented command's hover - summary, fields with their text, flags, where it is defined" + in);
        const std::vector<std::string> waits = sa::hover({.kind = sa::WordKind::kCommand, .name = "Wait"}, h.knowledge, lang);
        expect(waits.size() > 3 && waits.at(2) == unsure && has_line(waits, "Values:") &&
                   has_line(waits, "  Duration (unnamed number, default 0): milliseconds unless a unit flag is given."),
               "docs: a medium command's hover says it is not fully checked, its values' text" + in);
        const std::vector<std::string> field = sa::hover({.kind = sa::WordKind::kField, .name = "speed", .command = "Obj_MoveToNode"}, h.knowledge, lang, &bright);
        expect(field.size() == 3 && field.at(0) == "Speed: int | float - passed 877 times" && field.at(1) == "Speed in mph." && field.at(2) == "A field of Obj_MoveToNode" && bright == 2,
               "docs: a field's hover - its facts, its text" + in);
        const std::vector<std::string> missing = sa::hover({.kind = sa::WordKind::kCommand, .name = "add"}, h.knowledge, lang);
        expect(missing.size() == 3 && missing.at(1).starts_with("Not a command of this game: calling it does nothing") &&
                   missing.at(2).starts_with("No script of this name") && !has_line(missing, "Defined in src/script_qb/cscript_exec.cpp:418"),
               "docs: a name nothing defines - its hover says it isn't a command of this game (no 'defined in')" + in);
        sa::CallSite at_speed;
        at_speed.found = true;
        at_speed.in_fields = true;
        at_speed.at_key = true;
        at_speed.field = "Speed";
        expect(sa::signature(move, at_speed, lang).doc == "Speed in mph.", "docs: the signature shows the field being typed's text" + in);
        sa::CallSite blank = at_speed;
        blank.field.clear();
        expect(sa::signature(move, blank, lang).doc == "Moves the object in a straight line to a node.", "docs: with no field typed, the command's summary" + in);
    }
    sa::CallSite at_flag;
    at_flag.found = true;
    at_flag.in_fields = true;
    at_flag.at_key = true;
    at_flag.field = "orient";
    const sa::Signature flag_sig = sa::signature(move, at_flag, st::Lang::kQ);
    bool unknown_piece = false;
    for (const sa::Piece& piece : flag_sig.pieces) {
        unknown_piece = unknown_piece || piece.text.ends_with("?");
    }
    expect(flag_sig.doc == "Orient - When put there at once (no Speed, no time): take the node's angles." && flag_sig.detail == "A flag - Orient" && !unknown_piece,
           "docs: Q - a documented flag typed where a field goes: its text, not an unknown field");
    expect(sa::completion_detail(move) == "Moves the object in a straight line to a node." &&
               sa::completion_detail(wait) == "Pauses the script. " + unsure && sa::completion_detail(facts.commands.at("game_helper")).empty(),
           "docs: the completion list's detail - the summary (medium: not fully checked); none undocumented");
    const std::vector<sa::FieldItem> items = sa::complete_fields(move, "sp", 10);
    expect(items.size() == 1 && items.front().description == "Speed in mph.", "docs: a field completing carries its text");
    expect(sa::about(facts.commands.at("add")) == "Not a command of this game - the game calls it once", "docs: what a missing name is");
}

void check_help_rules(const Harness& h)
{
    const sa::Facts& facts = h.facts;
    expect(facts.commands.size() == 5 && facts.key == "check", "help: the facts file read (5 commands, its key)");
    const sa::CommandFacts& move = facts.commands.at("obj_movetonode");
    expect(move.kind == sa::Kind::kMember && move.components.size() == 2 && move.fields.size() == 2 && move.flags.size() == 1 && move.calls == 2378,
           "help: a member function's facts - its components, fields, flags and calls");
    expect(facts.commands.at("wait").waits == sa::Waits::kYes && facts.commands.at("wait").values == "int 16044, float 7412", "help: a C function that waits, its values");
    expect(!sa::level_only(facts.commands.at("game_helper")) && sa::level_only(facts.commands.at("level_helper")),
           "help: a level's script (in its folder or an overlay's levels folder) is the level's alone");
    sa::Facts bad;
    expect(!sa::parse_facts("not facts\n", &bad), "help: a file that isn't facts is refused");
    sa::Knowledge k = h.knowledge;
    k.own.clear();
    k.loaded = [](const std::string&) { return false; };
    expect(k.find("WAIT") != nullptr && k.find("level_helper") == nullptr, "help: names have no case; a level's script unknown while not loaded");
    k.loaded = [](const std::string&) { return true; };
    expect(k.find("level_helper") != nullptr, "help: a level's script known while loaded");

    // where in a call the cursor is (the TypeScript syntax)
    const sa::TsSyntax ts;
    const std::string text = "script(\"x\", function* (p) {\n"
                             "    yield* Obj_MoveToNode({ name: N.Path01, sp\n"
                             "    yield* Wait(1, N.sec\n"
                             "    yield* on(N.Ped01).Obj_MoveToNode(vec(1, 2\n"
                             "    yield* SendException(\"Wait(\", 1\n"
                             "    const loop = repeat(); do { } while (loop.again(\n"
                             "    if (test(fn.GotParam({ name: N.x\n";
    sa::CallSite site = ts.call_at(text, 1, 46);
    expect(site.found && site.command == "Obj_MoveToNode" && site.in_fields && site.at_key && site.key_prefix == "sp" && site.key_start == 44 &&
               site.argument == 0 && !site.on_object,
           "help: a field's key typed in a call's braces");
    site = ts.call_at(text, 1, 36);
    expect(site.found && site.in_fields && !site.at_key && site.field == "name", "help: a field's value: the field it is of");
    site = ts.call_at(text, 2, 24);
    expect(site.found && site.command == "Wait" && site.argument == 1 && !site.in_fields, "help: the second value of a call");
    site = ts.call_at(text, 3, 46);
    expect(site.found && site.command == "Obj_MoveToNode" && site.on_object && site.argument == 0, "help: an object's command, a vec inside it isn't a call");
    site = ts.call_at(text, 4, 36);
    expect(site.found && site.command == "SendException" && site.argument == 1, "help: a ( in a string is no call");
    site = ts.call_at("    const loop = repeat(); do { } while (loop.again(\n", 0, 52);
    expect(!site.found, "help: loop.again( is no command's call");
    site = ts.call_at("    if (test(fn.GotParam({ name: N.x\n", 0, 36);
    expect(site.found && site.command == "GotParam" && site.in_fields && site.field == "name", "help: fn.F( is a C function's call");
    expect(!ts.call_at("yield* Wait(1); // Wait(\n", 0, 24).found, "help: a ( in a comment is no call");

    // what a word is
    const std::string words = "    yield* on(N.Ped01).Obj_MoveToNode({ name: p.speed });\nscript(\"my_own\", function* (p) {\n";
    expect(ts.word_at(words, 0, 17).kind == sa::WordKind::kNode && ts.word_at(words, 0, 17).name == "Ped01", "help: N.<name> is a node");
    expect(ts.word_at(words, 0, 26).kind == sa::WordKind::kCommand && ts.word_at(words, 0, 26).name == "Obj_MoveToNode", "help: an object's command");
    const sa::Word field = ts.word_at(words, 0, 42);
    expect(field.kind == sa::WordKind::kField && field.name == "name" && field.command == "Obj_MoveToNode", "help: a field's key, with its command");
    expect(ts.word_at(words, 0, 50).kind == sa::WordKind::kNone, "help: p.<name> tells nothing");
    expect(ts.word_at(words, 1, 10).kind == sa::WordKind::kScriptName && ts.word_at(words, 1, 10).name == "my_own", "help: a script's own name");
    expect(ts.word_at(words, 0, 7).kind == sa::WordKind::kNone, "help: a keyword tells nothing");

    // the file's own scripts
    const std::vector<sa::CommandFacts> own = ts.file_scripts("import { script } from \"qb\";\n"
                                                              "script(\"mine\", { speed: 10, name: N.Ped01 }, function* (p) {\n"
                                                              "    yield* Wait(p.time);\n"
                                                              "});\n"
                                                              "script(\"other\", function* (p) {\n"
                                                              "});\n");
    expect(own.size() == 2 && own.front().name == "mine" && own.front().line == 2 && own.front().fields.size() == 3 &&
               own.front().fields.at(0).value == "10" && own.front().fields.at(1).value == "N.Ped01" && own.front().fields.at(2).name == "time" &&
               own.front().fields.at(2).read && own.at(1).fields.empty(),
           "help: the file's scripts, their defaults and the parameters they read");

    // the texts
    sa::CallSite speed_site;
    speed_site.found = true;
    speed_site.in_fields = true;
    speed_site.field = "Speed";
    const sa::Signature sig = sa::signature(move, speed_site);
    std::string pieces;
    std::string active;
    for (const sa::Piece& piece : sig.pieces) {
        pieces += piece.text;
        if (piece.active) {
            active += piece.text;
        }
    }
    expect(pieces == "Obj_MoveToNode({ name: name, Speed: int | float }, N.Orient)" && active == "Speed: int | float",
           "help: the signature, the field being typed marked (" + pieces + ")");
    expect(sig.detail == "Speed: int | float - passed 877 times" && sig.doc == "Speed in mph." &&
               sig.about == "Member function (motion, skatercorephysics) - Waits: No - use Obj_WaitMove. - the game calls it 2378 times",
           "help: the signature's lines - the field's facts, its documentation, the command (" + sig.detail + " / " + sig.doc + " / " + sig.about + ")");
    sa::CallSite value_site;
    value_site.found = true;
    value_site.argument = 1;
    const sa::Signature wait = sa::signature(facts.commands.at("wait"), value_site);
    expect(wait.pieces.size() == 3 && wait.pieces.at(1).active && wait.pieces.at(1).text == "int | float, N.Seconds | N.frames" &&
               wait.detail == "Values: int | float - Flags: N.Seconds, N.frames" &&
               wait.doc == "Duration (unnamed number, default 0): milliseconds unless a unit flag is given.",
           "help: a call's values marked when not in its braces, their documentation under them");
    sa::CallSite new_field = speed_site;
    new_field.field = "Bogus";
    expect(sa::signature(move, new_field).detail == "Bogus: not passed by the game's scripts", "help: a field the game never passes");
    expect(sa::field_line(facts.commands.at("game_helper").fields.at(0)) == "speed: int - passed 3 times - default 10" &&
               sa::field_line(facts.commands.at("game_helper").fields.at(1)) == "quiet - a flag by default",
           "help: a script's field lines - its default, a default flag");
    expect(sa::hint(move) == "(name, Speed, ...)" && sa::hint(facts.commands.at("wait")) == "(...)", "help: the completion list's parameters");
    const std::vector<sa::FieldItem> fields = sa::complete_fields(move, "s", 10);
    expect(fields.size() == 1 && fields.front().name == "Speed" && sa::complete_fields(move, "", 10).size() == 2 &&
               sa::complete_fields(move, "name", 10).empty(),
           "help: a call's fields completing a key (any case; one typed out isn't offered)");
    const std::vector<std::string> on_node = sa::hover({.kind = sa::WordKind::kNode, .name = "Ped01"}, h.knowledge);
    expect(on_node.size() == 2 && on_node.at(1) == "A node of this level - class Pedestrian", "help: a node's hover");
    const std::vector<std::string> on_cmd = sa::hover({.kind = sa::WordKind::kCommand, .name = "wait"}, h.knowledge);
    expect(on_cmd.size() >= 4 && on_cmd.at(0) == "Wait(...)" && on_cmd.at(1) == "Pauses the script." && on_cmd.at(3) == "C function - Waits: Yes. - the game calls it 25385 times",
           "help: a command's hover - its summary, then what it is");
    check_doc_help(h);
    expect(sa::hover({.kind = sa::WordKind::kCommand, .name = "Obj_ShadowOff"}, h.knowledge).size() == 2 &&
               sa::hover({.kind = sa::WordKind::kCommand, .name = "nothing_at_all"}, h.knowledge).empty(),
           "help: a member function no script calls; nothing for an unknown name");

    // errors as you type: the check's timing and the mark
    sa::DraftCheck check;
    expect(!sa::check_due(&check, "saved", "saved", 0), "help: no draft, no check");
    expect(!sa::check_due(&check, "draft", "saved", 1000) && !sa::check_due(&check, "draft", "saved", 1700) && sa::check_due(&check, "draft", "saved", 1800),
           "help: a draft checked once typing pauses 0.8 s");
    sa::check_started(&check, "draft");
    expect(!sa::check_due(&check, "draft2", "saved", 5000), "help: one check at a time");
    sa::check_finished(&check, true, 3, "boom");
    sa::Mark mark = sa::mark_for(check, "draft2", "saved", false, 0, "");
    expect(mark.failed && mark.draft && mark.line == 3 && mark.error == "boom", "help: the last draft check's error marked (the text moved on since)");
    expect(sa::check_due(&check, "draft2", "saved", 5900), "help: the newer text checked in its turn");
    mark = sa::mark_for(check, "saved", "saved", true, 7, "file");
    expect(mark.failed && !mark.draft && mark.line == 7, "help: no draft: the saved file's compile marked");
    sa::check_started(&check, "draft2");
    sa::check_finished(&check, false, 0, "");
    expect(!sa::mark_for(check, "draft2", "saved", true, 7, "file").failed, "help: a draft that compiles marks nothing (the file's old error gone)");
    expect(!sa::check_due(&check, "draft2", "saved", 9000), "help: a text checked isn't checked again");
}

// The help driven through the widget: signature help opened by typing, followed, closed by Escape, opened by
// Ctrl+Shift+Space; a call's field completed; the hover by Ctrl+K Ctrl+I and by the mouse.
void check_help_typing(Harness* h, const std::string& header)
{
    const std::string head = header + "script(\"t\", function* (p) {\n    ";
    h->start(head + "\n});\n", head.size());
    std::string bad;
    h->type("yield* Obj_MoveToNode(", &bad);
    expect(h->assist.signature_open && !h->assist.signature.pieces.empty() && h->assist.signature.pieces.front().text == "Obj_MoveToNode(",
           "help typed: ( opens the signature");
    h->type("{ ", &bad);
    expect(h->assist.signature_open && h->assist.signature.detail.empty(), "help typed: { in the call keeps it, in its braces");
    h->type("Sp", &bad);
    expect(h->completion.listing && !h->completion.items.empty() && h->completion.items.front().label == "Speed" &&
               h->completion.items.front().kind == st::ItemKind::kField,
           "help typed: a key in the braces completes from the call's fields");
    h->type("@Tab@", &bad);
    const std::string after_tab = h->editor.GetText();
    expect(after_tab.find("Obj_MoveToNode({ Speed})") != std::string::npos, "help typed: the field accepted (nothing bound for it): " + shown(after_tab.substr(head.size())));
    std::string active;
    for (const sa::Piece& piece : h->assist.signature.pieces) {
        if (piece.active) {
            active += piece.text;
        }
    }
    expect(h->assist.signature_open && active == "Speed: int | float", "help typed: the field typed is the one marked (" + active + ")");
    h->type("@Esc@", &bad);
    expect(!h->assist.signature_open && h->editor.GetText() == after_tab, "help typed: Escape closes the signature");
    h->type("@C-S-Space@", &bad);
    expect(h->assist.signature_open && h->editor.GetText() == after_tab, "help typed: Ctrl+Shift+Space opens it again (no space typed)");
    h->type("@End@", &bad);
    expect(!h->assist.signature_open, "help typed: the cursor out of the call closes it");

    // the hover: Ctrl+K Ctrl+I at the cursor, Escape closing it; the mouse resting on a word
    h->start(head + "yield* Wait(1, N.Seconds);\n});\n", head.size() + 9);
    h->type("@C-k@@C-i@", &bad);
    expect(!h->assist.hover.empty() && h->assist.hover.front() == "Wait(...)" && h->editor.GetText() == head + "yield* Wait(1, N.Seconds);\n});\n",
           "help typed: Ctrl+K Ctrl+I shows the hover at the cursor (nothing typed)");
    h->type("@Esc@", &bad);
    expect(h->assist.hover.empty(), "help typed: Escape closes the hover");
    const int line = static_cast<int>(std::ranges::count(head, '\n')) + 1 - h->first_line;
    h->rest_mouse(line, 13, 10);
    expect(h->assist.hover.empty(), "help typed: the mouse hover waits its moment");
    h->rest_mouse(line, 13, 40);
    expect(!h->assist.hover.empty() && h->assist.hover.front() == "Wait(...)", "help typed: the mouse resting on a command shows its hover");
    h->rest_mouse(line, 24, 40);
    expect(h->assist.hover.size() == 2 && h->assist.hover.front() == "N.Seconds", "help typed: on an N. name the node's hover");
    h->mouse_away();
    expect(h->assist.hover.empty(), "help typed: the mouse gone, the hover gone");
}

// (round QEDIT) Q's help: where in a statement the cursor is, what a word is, the file's own scripts.
void check_q_help_rules(const Harness& h)
{
    const sa::QSyntax q;
    const std::string text = "script q_x speed=10 name=Ped01 {\n"   // 0
                             "    Obj_MoveToNode name=Path01 sp\n"   // 1
                             "    Wait 1 sec\n"                       // 2
                             "    Ped01:Obj_MoveToNode (1.0, 2\n"    // 3
                             "    SendException \"Wait \" 1\n"        // 4
                             "    if ! IsAlive name=Ped01 {\n"       // 5
                             "        GoalManager_AddGoal name=g params={\n" // 6
                             "            goal_text=\"x\"\n"       // 7
                             "        }\n"                           // 8
                             "    }\n"                               // 9
                             "    Wait <time> \\\n"                // 10
                             "        seconds\n"                     // 11
                             "    // Wait 1\n"                       // 12
                             "}\n";
    sa::CallSite site = q.call_at(text, 1, 33);
    expect(site.found && site.command == "Obj_MoveToNode" && site.in_fields && site.at_key && site.key_prefix == "sp" && site.key_start == 31 && !site.on_object,
           "q help: a field's name typed after a command");
    site = q.call_at(text, 1, 26);
    expect(site.found && site.in_fields && !site.at_key && site.field == "name", "q help: a field's value - the field it is of");
    site = q.call_at(text, 2, 11);
    expect(site.found && site.command == "Wait" && site.argument == 1 && site.at_key, "q help: a value after another");
    site = q.call_at(text, 3, 32);
    expect(site.found && site.command == "Obj_MoveToNode" && site.on_object && site.argument == 0 && !site.in_fields,
           "q help: an object's command, inside a vector");
    site = q.call_at(text, 4, 25);
    expect(site.found && site.command == "SendException" && site.argument == 1, "q help: a word in a string is no command");
    expect(!q.call_at(text, 4, 21).found, "q help: inside a string, no call");
    site = q.call_at(text, 5, 26);
    expect(site.found && site.command == "IsAlive" && site.field == "name", "q help: if ! Command - its call");
    site = q.call_at(text, 7, 22);
    expect(site.found && site.command == "GoalManager_AddGoal" && site.in_fields && site.field == "params" && !site.at_key,
           "q help: inside a structure given to a command: the field it is the value of");
    site = q.call_at(text, 9, 5);
    expect(!site.found, "q help: a block closed - no call");
    site = q.call_at(text, 11, 15);
    expect(site.found && site.command == "Wait", "q help: a statement carried on by a backslash");
    expect(!q.call_at(text, 12, 13).found, "q help: in a comment, no call");
    expect(!q.call_at(text, 2, 6).found, "q help: typing the command itself: no call yet");

    // what a word is
    expect(q.word_at(text, 0, 9).kind == sa::WordKind::kScriptName && q.word_at(text, 0, 9).name == "q_x", "q help: a script's own name");
    const sa::Word field = q.word_at(text, 1, 21);
    expect(field.kind == sa::WordKind::kField && field.name == "name" && field.command == "Obj_MoveToNode", "q help: a field's name, with its command");
    expect(q.word_at(text, 1, 10).kind == sa::WordKind::kCommand && q.word_at(text, 1, 10).name == "Obj_MoveToNode", "q help: a statement's command");
    expect(q.word_at(text, 1, 28).kind == sa::WordKind::kNode && q.word_at(text, 1, 28).name == "Path01", "q help: a value's name - a node");
    expect(q.word_at(text, 3, 6).kind == sa::WordKind::kNode && q.word_at(text, 3, 13).kind == sa::WordKind::kCommand,
           "q help: obj:Command - the object a node, the member a command");
    expect(q.word_at(text, 5, 5).kind == sa::WordKind::kNone, "q help: a keyword tells nothing");
    expect(q.word_at(text, 10, 11).kind == sa::WordKind::kNone, "q help: a parameter tells nothing");

    // the file's own scripts
    const std::vector<sa::CommandFacts> own = q.file_scripts("// x\n"
                                                             "script mine speed=10 name=Ped01 quiet {\n"
                                                             "    Wait <time>\n"
                                                             "}\n"
                                                             "script other {\n"
                                                             "}\n");
    expect(own.size() == 2 && own.front().name == "mine" && own.front().line == 2 && own.front().fields.size() == 4 &&
               own.front().fields.at(0).value == "10" && own.front().fields.at(1).value == "Ped01" && own.front().fields.at(2).value == "(flag)" &&
               own.front().fields.at(3).name == "time" && own.front().fields.at(3).read && own.at(1).fields.empty(),
           "q help: the file's scripts, their defaults (a bare flag too) and the parameters they read");

    // the texts, in Q's own form
    const sa::CommandFacts& move = h.facts.commands.at("obj_movetonode");
    sa::CallSite at_speed;
    at_speed.found = true;
    at_speed.command = "Obj_MoveToNode";
    at_speed.in_fields = true;
    at_speed.field = "Speed";
    const sa::Signature sig = sa::signature(move, at_speed, st::Lang::kQ);
    std::string all;
    std::string active;
    for (const sa::Piece& piece : sig.pieces) {
        all += piece.text;
        if (piece.active) {
            active += piece.text;
        }
    }
    expect(all == "Obj_MoveToNode name=name Speed=int | float Orient" && active == "Speed=int | float", "q help: the signature in Q's form (" + all + ")");
    sa::Word node;
    node.kind = sa::WordKind::kNode;
    node.name = "Ped01";
    const std::vector<std::string> told = sa::hover(node, h.knowledge, st::Lang::kQ);
    expect(!told.empty() && told.front() == "Ped01", "q help: a node told without N.");
    node.name = "Wait";
    const std::vector<std::string> command = sa::hover(node, h.knowledge, st::Lang::kQ);
    expect(!command.empty() && command.front() == "Wait(...)", "q help: a value naming a command told as the command");
}

// (round QEDIT) Q's help as typed: the signature opened by a space after a command, its field marked as typed, a
// field completed as name=, the hover at the cursor.
void check_q_help_typing(Harness* h, const std::string& header)
{
    const std::string head = header + "script t {\n    ";
    h->start(head + "\n}\n", head.size());
    std::string bad;
    h->type("Obj_MoveToNode ", &bad);
    expect(h->assist.signature_open && !h->assist.signature.pieces.empty() && h->assist.signature.pieces.front().text == "Obj_MoveToNode ",
           "q help typed: a space after a command opens its signature");
    h->type("Sp", &bad);
    expect(h->completion.listing && !h->completion.items.empty() && h->completion.items.front().label == "Speed" &&
               h->completion.items.front().kind == st::ItemKind::kField,
           "q help typed: a field's name completes from the command's fields");
    h->type("@Tab@", &bad);
    const std::string after_tab = h->editor.GetText();
    expect(after_tab.find("Obj_MoveToNode Speed=\n") != std::string::npos, "q help typed: the field accepted as name=: " + shown(after_tab.substr(head.size())));
    std::string active;
    for (const sa::Piece& piece : h->assist.signature.pieces) {
        if (piece.active) {
            active += piece.text;
        }
    }
    expect(h->assist.signature_open && active == "Speed=int | float", "q help typed: the field typed is the one marked (" + active + ")");
    h->type("@Esc@", &bad);
    expect(!h->assist.signature_open && h->editor.GetText() == after_tab, "q help typed: Escape closes the signature");
    h->type("@C-S-Space@", &bad);
    expect(h->assist.signature_open && h->editor.GetText() == after_tab, "q help typed: Ctrl+Shift+Space opens it again (no space typed)");
    h->start(head + "Wait 1 seconds\n}\n", head.size() + 2);
    h->type("@C-k@@C-i@", &bad);
    expect(!h->assist.hover.empty() && h->assist.hover.front() == "Wait(...)", "q help typed: Ctrl+K Ctrl+I shows the command's hover");
    h->type("@Esc@", &bad);
}

} // namespace

int typing_checks()
{
    g_checked = 0;
    g_failed = 0;
    check_rules();
    Harness harness;
    check_help_rules(harness);
    std::size_t all = 0;
    for (const char* name : {"typing_corpus.txt", "typing_corpus_vscode.txt", "typing_corpus_q.txt"}) {
        std::string header;
        std::vector<Case> cases;
        const std::string path = std::string(THUG2_EDITOR_CHECK_DIR) + "/" + name;
        if (!read_corpus(path, &header, &cases)) {
            expect(false, "typing: the corpus " + path + " is read (each case's sections once)");
            return 1;
        }
        const bool q = std::string(name) == "typing_corpus_q.txt";
        harness.use_lang(q ? st::Lang::kQ : st::Lang::kTs);
        const std::size_t least = q ? 25 : 40;
        expect(cases.size() >= least, "typing: the corpus " + std::string(name) + " has its cases (" + std::to_string(cases.size()) + ")");
        for (const Case& c : cases) {
            run_case(&harness, header, c);
        }
        if (std::string(name) == "typing_corpus.txt") {
            check_help_typing(&harness, header);
        }
        if (q) {
            check_q_help_typing(&harness, header);
        }
        all += cases.size();
    }
    harness.use_lang(st::Lang::kTs);
    check_q_help_rules(harness);
    std::printf("typing checks: %d checked, %d failed (%zu cases)\n", g_checked, g_failed, all);
    return g_failed == 0 ? 0 : 1;
}
