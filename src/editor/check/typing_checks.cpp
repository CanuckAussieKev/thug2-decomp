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

#include "editor/level_editor_script_editor.h"
#include "editor/level_editor_script_text.h"
#include "imgui.h"

namespace {

namespace se = frontend::level_editor::script_editor;
namespace st = frontend::level_editor::script_text;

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

struct Harness {
    se::ScriptEditor editor;
    se::Completion completion;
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
            sources.bound = st::own_bound_names(editor.GetText());
            return sources;
        };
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
        se::frame(&editor, &completion, "##scripttext", &focused, &text_focused);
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
            {"u", ImGuiKey_U},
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

} // namespace

int typing_checks()
{
    g_checked = 0;
    g_failed = 0;
    check_rules();
    Harness harness;
    std::size_t all = 0;
    for (const char* name : {"typing_corpus.txt", "typing_corpus_vscode.txt"}) {
        std::string header;
        std::vector<Case> cases;
        const std::string path = std::string(THUG2_EDITOR_CHECK_DIR) + "/" + name;
        if (!read_corpus(path, &header, &cases)) {
            expect(false, "typing: the corpus " + path + " is read (each case's sections once)");
            return 1;
        }
        expect(cases.size() >= 40, "typing: the corpus " + std::string(name) + " has its cases (" + std::to_string(cases.size()) + ")");
        for (const Case& c : cases) {
            run_case(&harness, header, c);
        }
        all += cases.size();
    }
    std::printf("typing checks: %d checked, %d failed (%zu cases)\n", g_checked, g_failed, all);
    return g_failed == 0 ? 0 : 1;
}
