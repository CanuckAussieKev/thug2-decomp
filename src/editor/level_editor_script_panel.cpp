// NOT ORIGINAL - the level editor's Script panel (level_editor_script_panel.h).

#include "editor/level_editor_script_panel.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_prefs.h"
#include "editor/level_editor_script_assist.h"
#include "editor/level_editor_script_editor.h"
#include "editor/level_editor_script_help.h"
#include "editor/level_editor_script.h"
#include "editor/level_editor_script_text.h"
#include "editor/level_editor_ui_app.h"
#include "editor/level_editor_ui_theme.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/script/cscript.h"
#include "engine/script/script_tables.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "platform/run_log.h"
#include "platform/sdl_time.h"

namespace frontend::level_editor::script_panel {

namespace {

namespace st = script_text;
using script_editor::ScriptEditor;

constexpr const char* kWindow = "Script###scriptpanel";
constexpr uint32_t kLookEveryMs = 500;      // the file looked at twice a second (as the watcher does)
constexpr int kListRows = 10;               // its rows shown before it scrolls
constexpr int kListDetailChars = 60;        // (round EDOCS) the chosen item's documentation wraps at this many columns
constexpr std::size_t kMostTokenLength = 512; // (a token's look-ahead in a long line)
constexpr float kFirstWidth = 0.55F, kFirstHeight = 0.7F; // the first floating size: of the display
constexpr float kTintAlpha = 0.06F;
constexpr float kBarWidth = 0.35F; // the region bar: of the gutter's glyph

// The colours (VS Code's dark theme's, as the widget's palette: ImGui's ABGR).
constexpr ImU32 kKeyword = IM_COL32(86, 156, 214, 255);
constexpr ImU32 kString = IM_COL32(206, 145, 120, 255);
constexpr ImU32 kNumber = IM_COL32(181, 206, 168, 255);
constexpr ImU32 kComment = IM_COL32(106, 153, 85, 255);
constexpr ImU32 kCommand = IM_COL32(220, 220, 170, 255);
constexpr ImU32 kScriptName = IM_COL32(197, 134, 192, 255);
constexpr ImU32 kNodeName = IM_COL32(79, 193, 255, 255);
constexpr ImU32 kIdentifier = IM_COL32(156, 220, 254, 255);
constexpr ImU32 kErrorLine = IM_COL32(244, 71, 71, 200);
constexpr ImU32 kErrorText = IM_COL32(244, 71, 71, 40);
constexpr ImU32 kWarnLine = IM_COL32(204, 167, 0, 200);
constexpr ImU32 kWarnText = IM_COL32(204, 167, 0, 32);
constexpr ImU32 kRegionBar = IM_COL32(86, 156, 214, 200);
constexpr ImU32 kByHandBar = IM_COL32(230, 180, 80, 230);

struct Draft {
    std::string base, text;
};

struct PanelState {
    bool open = false;
    bool focus = false;   // focus asked for (the next frame)
    bool focused = false; // the window had the focus last frame
    uint32_t key = 0;     // the copy the text is of
    std::string path;
    bool loaded = false;
    bool rendered = false; // (the widget drawn once since the text was set: its view known)
    std::string base;     // the file's text as last read, saved or folded (st::on_disk)
    std::string text;     // the panel's, this frame
    std::string asked;    // (asking: the disk's text asked about)
    bool asking = false;
    uint32_t next_look = 0;
    int go_line = -1;       // asked to show this line (from 0) once loaded
    std::string go_region;  // or this region's
    std::string take_back;  // Write Again asked from inside the widget (done before it draws again)
    std::map<uint32_t, Draft> drafts; // other copies' drafts
    ScriptEditor editor;
    bool set_up = false;
    TextEditor::Language language;   // TypeScript's
    TextEditor::Language q_language; // (round QEDIT) Q's - NeverScript's text
    st::Lang lang = st::Lang::kTs;   // the file's (script_file::language)
    bool asking_delete = false;
    st::Words words;
    st::Context context;          // (the colouring's: the line being coloured)
    uintptr_t context_line = 0;
    const ImWchar* context_at = nullptr;
    std::string regions_of;       // the text the regions are of
    std::vector<script_rules::FileRegion> regions;
    std::string markers_of;       // what the markers were made of
    // where the text is: the child window's origin with its scroll (noted by the gutter's decorator)
    ImVec2 origin{};
    bool text_focused = false; // the text itself (not its find box) had the keyboard last frame
    script_editor::Completion completion;
    std::vector<std::string> nodes;    // the level's node names (read as the list opens)
    std::vector<std::string> commands; // the game's (read once)
    std::map<std::string, std::string> hints;
    bool commands_read = false;
    // (round EDHINTS) the help: what is known (the game's facts, the file's own scripts, the level's nodes), the
    // syntax it reads, the as-you-type check
    script_assist::TsSyntax syntax;
    script_assist::QSyntax q_syntax; // (round QEDIT)
    script_assist::Knowledge knowledge;
    script_editor::Assist assist;
    const script_assist::Facts* facts_seen = nullptr;
    std::vector<std::string> game_scripts;
    std::set<std::string> members; // the exe's member functions, lower case
    std::string own_of;            // the text the file's own scripts were read from
    script_assist::DraftCheck draft;
};

PanelState& state()
{
    static core::NoDestroy<PanelState> panel;
    return panel.get();
}

bool has_draft() { return state().loaded && state().text != state().base; }

// --- colouring ------------------------------------------------------------------------------------------------------

TextEditor::Color colour_of(st::Tok tok)
{
    switch (tok) {
    case st::Tok::kSpace:
        return TextEditor::Color::whitespace;
    case st::Tok::kKeyword:
        return TextEditor::Color::keyword;
    case st::Tok::kString:
    case st::Tok::kTemplate:
        return TextEditor::Color::string;
    case st::Tok::kComment:
        return TextEditor::Color::comment;
    case st::Tok::kNumber:
        return TextEditor::Color::number;
    case st::Tok::kCommand:
        return TextEditor::Color::knownIdentifier;
    case st::Tok::kScriptName:
        return TextEditor::Color::preprocessor;
    case st::Tok::kNodeName:
        return TextEditor::Color::declaration;
    case st::Tok::kPunct:
        return TextEditor::Color::punctuation;
    case st::Tok::kIdentifier:
        return TextEditor::Color::identifier;
    }
    return TextEditor::Color::text;
}

// The widget's language for the file: its comments and template literals by the widget's markers (they run over
// lines), everything else by script_text::next_token.
TextEditor::Iterator tokenize(TextEditor::Iterator start, TextEditor::Iterator end, TextEditor::Color& color)
{
    PanelState& s = state();
    const std::size_t left = end - start;
    const ImWchar* at = start.operator->();
    // (a new line, or the same one coloured again: the context starts afresh - the widget colours a line from its
    // start, token by token, and never says so)
    const auto line = reinterpret_cast<uintptr_t>(at) + (left * sizeof(TextEditor::Glyph));
    if (line != s.context_line || at <= s.context_at) {
        s.context = {};
        s.context_line = line;
    }
    s.context_at = at;
    std::u32string rest;
    rest.reserve(std::min(left, kMostTokenLength));
    TextEditor::Iterator it = start;
    for (std::size_t k = 0; k < left && k < kMostTokenLength; ++k, ++it) {
        rest.push_back(static_cast<char32_t>(*it));
    }
    st::Tok tok = st::Tok::kSpace;
    const std::size_t length = std::max<std::size_t>(1, st::next_token(rest, s.words, &s.context, &tok, s.lang));
    color = colour_of(tok);
    TextEditor::Iterator stop = start;
    for (std::size_t k = 0; k < length && k < left; ++k) {
        ++stop;
    }
    return stop;
}

void read_commands()
{
    PanelState& s = state();
    if (s.commands_read) {
        return;
    }
    s.commands_read = true;
    std::set<std::string> names;
    for (const script::NativeCommand& command : script::cfunction_table()) {
        if (command.name != nullptr && command.name[0] != '\0') {
            names.insert(command.name);
        }
    }
    for (const char* name : script::member_function_names()) {
        if (name != nullptr && name[0] != '\0') {
            names.insert(name);
        }
    }
    s.commands.assign(names.begin(), names.end());
    s.words.commands = names;
    for (const char* name : script::member_function_names()) {
        if (name != nullptr && name[0] != '\0') {
            s.members.insert(script_assist::lower(name));
        }
    }
}

// --- the help (round EDHINTS) ---------------------------------------------------------------------------------------

// The level's node named `name`, as the hover tells it.
std::string node_info(const std::string& name)
{
    const int at = nodes::get_find(checksums::hash_from_text(name.c_str()));
    if (at < 0 || static_cast<std::size_t>(at) >= nodes::get_all().size()) {
        return {};
    }
    const nodes::Elem& node = core::at(nodes::get_all(), static_cast<std::size_t>(at));
    std::string out = lang::tr("A node of this level");
    if (const char* cls = object_edit::get_name_of(node.cls)) {
        out += std::string(" - ") + lang::tr("class") + " " + cls;
    }
    if (const char* type = object_edit::get_name_of(node.type)) {
        out += std::string(", ") + lang::tr("type") + " " + type;
    }
    if (node.has_pos_) {
        std::array<char, 96> at_text{};
        std::snprintf(at_text.data(), at_text.size(), " - (%.0f, %.0f, %.0f)", static_cast<double>(node.pos.x), static_cast<double>(node.pos.y),
                      static_cast<double>(node.pos.z));
        out += at_text.data();
    }
    return out;
}

// What the help knows, brought up to date: the facts once read (the completion list's hints and game scripts from
// them), the file's own scripts as the text changed.
void update_knowledge()
{
    PanelState& s = state();
    script_help::make_facts();
    script_help::tick();
    if (const script_assist::Facts* facts = script_help::facts(); facts != s.facts_seen) {
        s.facts_seen = facts;
        s.knowledge.facts = facts;
        s.hints.clear();
        s.game_scripts.clear();
        if (facts != nullptr) {
            for (const auto& [key, command] : facts->commands) {
                s.hints[key] = script_assist::hint(command);
                if (command.kind == script_assist::Kind::kScript && !script_assist::level_only(command)) {
                    s.game_scripts.push_back(command.name);
                }
            }
        }
    }
    if (!s.knowledge.node_info) {
        s.knowledge.node_info = node_info;
        s.knowledge.loaded = [](const std::string& name) { return script::script_exists(checksums::hash_from_text(name.c_str())); };
        s.knowledge.member = [](const std::string& name) { return state().members.contains(script_assist::lower(name)); };
        s.assist.syntax = s.lang == st::Lang::kQ ? static_cast<const script_assist::Syntax*>(&s.q_syntax) : &s.syntax;
        s.assist.knowledge = []() -> const script_assist::Knowledge& { return state().knowledge; };
        script_assist::set_translate(&lang::tr);
    }
    if (s.own_of != s.text) {
        s.own_of = s.text;
        s.knowledge.own = s.assist.syntax->file_scripts(s.text);
    }
}

// Errors as you type: the draft checked by the save's compiler once typing pauses (script_assist::check_due).
void check_draft()
{
    PanelState& s = state();
    bool failed = false;
    int line = 0;
    std::string error;
    if (script_help::draft_check_done(&failed, &line, &error)) {
        script_assist::check_finished(&s.draft, failed, line, error);
    }
    if (script_assist::check_due(&s.draft, s.text, s.base, platform::ticks_ms()) && script_help::start_draft_check(s.text, s.lang)) {
        script_assist::check_started(&s.draft, s.text);
    }
}

void set_up()
{
    PanelState& s = state();
    if (s.set_up) {
        return;
    }
    s.set_up = true;
    read_commands();
    TextEditor::Language& language = s.language;
    language.name = "TypeScript";
    language.singleLineComment = "//";
    language.commentStart = "/*";
    language.commentEnd = "*/";
    language.otherStringStart = "`";
    language.otherStringEnd = "`";
    language.stringEscape = '\\';
    language.isPunctuation = [](ImWchar c) {
        static constexpr std::string_view kPunctuation = "()[]{}<>;,.:+-*/%=!&|^~?";
        return c < 0x80 && kPunctuation.find(static_cast<char>(c)) != std::string_view::npos;
    };
    language.customTokenizer = tokenize;
    // (round QEDIT) Q: // and /* */ comments, "..." strings with \ escapes; no template strings
    TextEditor::Language& q = s.q_language;
    q.name = "Q";
    q.singleLineComment = "//";
    q.commentStart = "/*";
    q.commentEnd = "*/";
    q.stringEscape = '\\';
    q.isPunctuation = [](ImWchar c) {
        static constexpr std::string_view kPunctuation = "()[]{}<>,.:+-*/=!&|";
        return c < 0x80 && kPunctuation.find(static_cast<char>(c)) != std::string_view::npos;
    };
    q.customTokenizer = tokenize;
    TextEditor::Palette palette = TextEditor::GetDarkPalette();
    auto set = [&](TextEditor::Color which, ImU32 colour) { core::at(palette, static_cast<std::size_t>(which)) = colour; };
    set(TextEditor::Color::keyword, kKeyword);
    set(TextEditor::Color::string, kString);
    set(TextEditor::Color::number, kNumber);
    set(TextEditor::Color::comment, kComment);
    set(TextEditor::Color::knownIdentifier, kCommand);
    set(TextEditor::Color::preprocessor, kScriptName);
    set(TextEditor::Color::declaration, kNodeName);
    set(TextEditor::Color::identifier, kIdentifier);
    ScriptEditor& editor = s.editor;
    editor.set_up();
    editor.SetPalette(palette);
    editor.SetTabSize(4);
    editor.SetShowWhitespacesEnabled(false);
    editor.SetShowScrollbarMiniMapEnabled(true);
    editor.SetLanguage(s.lang == st::Lang::kQ ? &s.q_language : &s.language);
    editor.set_lang(s.lang);
    editor.SetFindButtonLabel(lang::tr("Find"));
    editor.SetFindAllButtonLabel(lang::tr("Find All"));
    editor.SetReplaceButtonLabel(lang::tr("Replace"));
    editor.SetReplaceAllButtonLabel(lang::tr("Replace All"));
    // The gutter: each region a bar (amber when edited by hand) with its label on hover, its lines tinted.
    editor.SetLineDecorator(-1.0F, [](TextEditor::Decorator& decorator) {
        PanelState& st_ = state();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        st_.origin = ImVec2(ImGui::GetWindowPos().x - ImGui::GetScrollX(), at.y - (static_cast<float>(decorator.line) * decorator.height));
        const int line = decorator.line + 1;
        const auto region = std::ranges::find_if(st_.regions, [&](const script_rules::FileRegion& r) {
            return line >= r.begin_line && line <= r.end_line;
        });
        if (region == st_.regions.end()) {
            return;
        }
        const ImU32 bar = region->by_hand ? kByHandBar : kRegionBar;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float width = decorator.glyphSize.x * kBarWidth;
        draw->AddRectFilled(at, ImVec2(at.x + width, at.y + decorator.height), bar);
        ImVec4 tint = ImGui::ColorConvertU32ToFloat4(bar);
        tint.w = kTintAlpha;
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth();
        draw->AddRectFilled(ImVec2(at.x + width, at.y), ImVec2(right, at.y + decorator.height), ImGui::ColorConvertFloat4ToU32(tint));
        if (ImGui::IsMouseHoveringRect(at, ImVec2(at.x + decorator.width, at.y + decorator.height))) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(region->label.c_str());
            if (region->by_hand) {
                gui::text_colored(ui_theme::kWarningColour, "%s", lang::tr("Edited by hand: the editor leaves it"));
            }
            ImGui::EndTooltip();
        }
    });
    // Right-click a line number: Write Again for a region edited by hand.
    editor.SetLineNumberContextMenuCallback([](int line) {
        const PanelState& ps = state();
        for (const script_rules::FileRegion& region : ps.regions) {
            if (line + 1 >= region.begin_line && line + 1 <= region.end_line) {
                gui::text_disabled("%s", region.label.c_str());
                if (region.by_hand && ImGui::MenuItem(lang::tr("Write Again"))) {
                    state().take_back = region.kind + " " + region.key; // (not while the widget draws its text)
                }
                return;
            }
        }
        gui::text_disabled("%s", lang::tr("Your own code"));
    });
}

// --- the file -------------------------------------------------------------------------------------------------------

std::vector<std::string> node_names();

// (round QEDIT) The panel's language: the widget's colours, typing and help follow it.
void set_lang(st::Lang lang)
{
    PanelState& s = state();
    const bool same = lang == s.lang;
    s.lang = lang;
    s.editor.SetLanguage(lang == st::Lang::kQ ? &s.q_language : &s.language);
    s.editor.set_lang(lang);
    if (s.assist.syntax != nullptr) {
        s.assist.syntax = lang == st::Lang::kQ ? static_cast<const script_assist::Syntax*>(&s.q_syntax) : &s.syntax;
    }
    if (!same) {
        s.words.bound.clear();
        s.words.scripts.clear();
        s.own_of.clear();
        s.regions_of.clear();
        s.markers_of.clear();
        s.draft = {};
        script_editor::close_help(&s.assist);
        script_editor::close_list(&s.completion);
    }
}

// The panel's text set to `text`: as one change of the lines that differ (the cursor and the view kept, undo can
// take it back), or all at once the first time.
void show_text(const std::string& text, bool first)
{
    PanelState& s = state();
    if (first || !s.rendered) {
        s.editor.set_text(text);
        s.rendered = false;
    } else {
        const st::LineChange change = st::line_change(s.editor.GetText(), text);
        if (!change.same) {
            s.editor.replace(change.line, 0, change.line + change.old_lines, 0, change.text);
        }
    }
    s.text = s.editor.GetText();
    s.markers_of.clear();
}

// The current copy's file read into the panel (a draft kept for it brought back; none: the file made when it isn't
// there yet).
void load()
{
    PanelState& s = state();
    const uint32_t key = layout::copy_key();
    if (s.loaded && key == s.key && s.path == script_file::script_path()) {
        return;
    }
    if (s.loaded && has_draft()) {
        s.drafts[s.key] = {.base = s.base, .text = s.text}; // (another copy's draft, kept while the editor runs)
    }
    s.loaded = false;
    s.asking = false;
    s.key = key;
    s.path = script_file::script_path();
    set_lang(script_file::language());
    if (s.path.empty()) {
        return;
    }
    std::string disk;
    if (!fs::read_text(s.path, &disk)) {
        if (script_file::file_coming()) {
            return; // (round QEDIT: made from the other language's first - the panel waits for it)
        }
        script_file::ensure_file();
        fs::read_text(s.path, &disk);
    }
    std::erase(disk, '\r');
    s.base = disk;
    std::string text = disk;
    if (const auto kept = s.drafts.find(key); kept != s.drafts.end()) {
        s.base = kept->second.base;
        text = kept->second.text;
        s.drafts.erase(kept);
    }
    show_text(text, true);
    s.loaded = true;
    s.next_look = 0;
    get_log("level editor: Script panel - %s", s.path.c_str());
}

void save()
{
    PanelState& s = state();
    if (!s.loaded) {
        return;
    }
    std::string why;
    fs::disk().make_folder(layout::layouts_folder().c_str());
    if (!fs::write_whole(s.path, s.text, {}, &why)) {
        hud::get_message(lang::tr("The script can't be written"));
        get_log("level editor: ERROR - script file %s not written: %s", s.path.c_str(), why.c_str());
        return;
    }
    s.base = s.text;
    s.asking = false;
    get_log("level editor: script file %s saved from the Script panel", s.path.c_str());
}

// The file looked at: changed on disk, the rule decides (script_text::on_disk).
void look_at_disk()
{
    PanelState& s = state();
    const uint32_t now = platform::ticks_ms();
    if (!s.loaded || now < s.next_look) {
        return;
    }
    s.next_look = now + kLookEveryMs;
    std::string disk;
    if (!fs::read_text(s.path, &disk)) {
        return;
    }
    std::erase(disk, '\r');
    if (s.asking && disk == s.asked) {
        return;
    }
    switch (st::on_disk(s.base, s.text, disk)) {
    case st::OnDisk::kSame:
        break;
    case st::OnDisk::kReload:
        show_text(disk, false);
        s.base = disk;
        s.asking = false;
        break;
    case st::OnDisk::kAsk:
        s.asking = true;
        s.asked = disk;
        break;
    }
}

// --- markers and regions --------------------------------------------------------------------------------------------

void update_regions()
{
    PanelState& s = state();
    if (s.regions_of != s.text) {
        s.regions_of = s.text;
        s.regions = script_rules::file_regions(s.text);
        if (s.lang == st::Lang::kQ) {
            // (round QEDIT) Q colours a value's name as a script of the file / a node of the level
            std::set<std::string> scripts;
            for (const std::string& name : script_rules::script_names(s.text, s.lang)) {
                scripts.insert(script_assist::lower(name));
            }
            if (s.words.nodes.empty()) {
                for (const std::string& name : node_names()) {
                    s.words.nodes.insert(script_assist::lower(name));
                }
            }
            if (scripts != s.words.scripts) {
                s.words.scripts = scripts;
                s.editor.SetLanguage(&s.q_language); // (coloured again)
            }
        } else {
            const std::set<std::string> bound = st::bound_names(s.text);
            if (bound != s.words.bound) {
                s.words.bound = bound;
                s.editor.SetLanguage(&s.language); // (coloured again: what is a command changed)
            }
        }
    }
    // The compile's fault on its line (the draft's as you type - round EDHINTS), the endless loops on theirs.
    const script_file::Status& status = script_file::status();
    const script_assist::Mark mark = script_assist::mark_for(s.draft, s.text, s.base, status.failed, status.line, status.error);
    std::string made = std::to_string(mark.failed ? mark.line : 0) + mark.error;
    for (const std::string& loop : status.endless) {
        made += "|" + loop;
    }
    if (made == s.markers_of) {
        return;
    }
    s.markers_of = made;
    s.editor.ClearMarkers();
    if (mark.failed && mark.line > 0) {
        s.editor.AddMarker(mark.line - 1, kErrorLine, kErrorText, mark.error, mark.error);
    }
    for (const std::string& loop : status.endless) {
        const int line = st::line_in(loop);
        if (line > 0) {
            const std::string text = loop + ": " + lang::tr("loops for ever without a wait");
            s.editor.AddMarker(line - 1, kWarnLine, kWarnText, text, text);
        }
    }
}

const script_rules::FileRegion* region_at_cursor()
{
    int line = 0;
    int index = 0;
    state().editor.cursor(&line, &index);
    for (const script_rules::FileRegion& region : state().regions) {
        if (line + 1 >= region.begin_line && line + 1 <= region.end_line) {
            return &region;
        }
    }
    return nullptr;
}

void go_to_line(int line)
{
    ScriptEditor& editor = state().editor;
    editor.SetCursor(line, 0);
    editor.ScrollToLine(line, TextEditor::Scroll::alignMiddle);
    editor.SetFocus();
}

void go_where_asked()
{
    PanelState& s = state();
    if (!s.loaded) {
        return;
    }
    if (!s.go_region.empty()) {
        for (const script_rules::FileRegion& region : script_rules::file_regions(s.text)) {
            if (region.kind + " " + region.key == s.go_region) {
                s.go_line = region.begin_line - 1;
            }
        }
        if (s.go_line < 0) {
            hud::get_message(lang::tr("Not in the script yet"));
        }
        s.go_region.clear();
    }
    if (s.go_line >= 0) {
        go_to_line(s.go_line);
        s.go_line = -1;
    }
}

// --- completion -----------------------------------------------------------------------------------------------------

std::vector<std::string> node_names()
{
    std::vector<std::string> out;
    for (const nodes::Elem& node : nodes::get_all()) {
        if (const char* name = object_edit::get_name_of(node.name)) {
            out.emplace_back(name);
        }
    }
    std::ranges::sort(out);
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

// What completes a word: the game's commands, the file's scripts, the level's nodes after N. (read again as the list
// opens), the names the file's own lines bind (another needs binding), the commands' hints.
st::Sources completion_sources(const st::Typed& typed, bool fresh)
{
    PanelState& s = state();
    st::Sources sources;
    sources.commands = s.commands;
    sources.scripts = script_rules::script_names(s.editor.GetText(), s.lang);
    sources.lang = s.lang;
    sources.binds = s.lang == st::Lang::kTs;
    sources.game_scripts = s.game_scripts;
    if (typed.where == st::Where::kNode) {
        if (fresh || s.nodes.empty()) {
            s.nodes = node_names();
        }
        sources.nodes = s.nodes;
    }
    if (s.lang == st::Lang::kTs) {
        sources.bound = st::own_bound_names(s.editor.GetText());
    }
    sources.hints = &s.hints;
    return sources;
}

void draw_list(float scale, ImFont* mono, ImFont* small_font)
{
    PanelState& s = state();
    script_editor::Completion& c = s.completion;
    if (!c.listing || c.items.empty()) {
        return;
    }
    const ImVec2 glyph = s.editor.glyph();
    const float x = s.origin.x + s.editor.text_offset() + (static_cast<float>(s.editor.column_of(c.typed_line, c.typed.start)) * glyph.x);
    const float y = s.origin.y + (static_cast<float>(c.typed_line + 1) * glyph.y);
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0F, 0.0F), ImVec2(FLT_MAX, glyph.y * static_cast<float>(kListRows) + (ImGui::GetStyle().WindowPadding.y * 2.0F)));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize;
    std::string detail;
    ImVec2 list_pos;
    ImVec2 list_size;
    if (ImGui::Begin("##scriptcomplete", nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        c.list_hovered = ImGui::IsWindowHovered();
        ImGui::PushFont(mono);
        const st::Item* picked = nullptr;
        for (int i = 0; i < static_cast<int>(c.items.size()); ++i) {
            const st::Item& item = core::at(c.items, static_cast<std::size_t>(i));
            ImGui::PushID(i);
            const char* tag = item.kind == st::ItemKind::kNode ? "N" : item.kind == st::ItemKind::kScript ? "S" : item.kind == st::ItemKind::kField ? "F" : "C";
            gui::text_disabled("%s", tag);
            ImGui::SameLine();
            if (ImGui::Selectable(item.label.c_str(), i == c.chosen, ImGuiSelectableFlags_None)) {
                picked = &item;
            }
            if (i == c.chosen && c.scroll_to_chosen) {
                ImGui::SetScrollHereY();
                c.scroll_to_chosen = false;
            }
            if (!item.hint.empty() || item.needs_binding) {
                ImGui::SameLine(0.0F, 2.0F * scale * glyph.x);
                ImGui::PushFont(small_font);
                gui::text_disabled("%s%s%s", item.hint.c_str(), item.hint.empty() ? "" : " ", item.needs_binding ? lang::tr("(binds it)") : "");
                ImGui::PopFont();
            }
            ImGui::PopID();
        }
        ImGui::PopFont();
        // (round EDOCS) the chosen item's documentation, drawn under the list once it is placed
        const st::Item& chosen = core::at(c.items, static_cast<std::size_t>(std::clamp(c.chosen, 0, static_cast<int>(c.items.size()) - 1)));
        detail = chosen.detail;
        if (detail.empty() && (chosen.kind == st::ItemKind::kCommand || chosen.kind == st::ItemKind::kScript)) {
            if (const script_assist::CommandFacts* command = s.knowledge.find(chosen.label)) {
                detail = script_assist::completion_detail(*command);
            }
        }
        list_pos = ImGui::GetWindowPos();
        list_size = ImGui::GetWindowSize();
        if (picked != nullptr) {
            const st::Item copy = *picked;
            script_editor::accept(&s.editor, &c, copy);
            s.text = s.editor.GetText();
        }
    }
    ImGui::End();
    if (!detail.empty()) {
        ImGui::SetNextWindowPos(ImVec2(list_pos.x, list_pos.y + list_size.y));
        if (ImGui::Begin("##scriptcompletedetail", nullptr, flags | ImGuiWindowFlags_NoInputs)) {
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
            ImGui::PushFont(small_font);
            ImGui::PushTextWrapPos(glyph.x * static_cast<float>(kListDetailChars));
            ImGui::TextUnformatted(detail.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
        }
        ImGui::End();
    }
}

// --- the window -----------------------------------------------------------------------------------------------------

void status_line(ImFont* small_font)
{
    PanelState& s = state();
    const script_file::Status& status = script_file::status();
    ImGui::PushFont(small_font);
    if (has_draft()) {
        gui::text_colored(ui_theme::kWarningColour, "%s", lang::tr("Unsaved"));
    } else {
        gui::text_disabled("%s", lang::tr("Saved"));
    }
    ImGui::SameLine();
    const script_assist::Mark mark = script_assist::mark_for(s.draft, s.text, s.base, status.failed, status.line, status.error);
    if (status.compiling && !mark.draft) {
        gui::text_disabled("%s", lang::tr("Compiling..."));
    } else if (mark.failed) {
        const std::string where = mark.line > 0 ? std::string(lang::tr("Line")) + " " + std::to_string(mark.line) + ": " : std::string();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kErrorLine));
        ImGui::TextUnformatted((where + mark.error).c_str());
        ImGui::PopStyleColor();
        if (mark.line > 0 && ImGui::IsItemClicked()) {
            go_to_line(mark.line - 1);
        }
    } else if (mark.draft) {
        gui::text_disabled("%s", lang::tr("No errors"));
    } else if (status.loaded) {
        gui::text_disabled("%s %d", lang::tr("Scripts loaded:"), static_cast<int>(status.scripts.size()));
    }
    int line = 0;
    int index = 0;
    s.editor.cursor(&line, &index);
    ImGui::SameLine();
    gui::text_disabled("  %s %d, %s %d", lang::tr("Ln"), line + 1, lang::tr("Col"), index + 1);
    ImGui::PopFont();
}

void toolbar()
{
    PanelState& s = state();
    ImGui::BeginDisabled(!has_draft());
    if (ImGui::Button(lang::tr("Save"))) {
        save();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", lang::tr("Ctrl+S"));
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Find"))) {
        s.editor.OpenFindReplaceWindow();
    }
    ImGui::SetItemTooltip("%s", lang::tr("Ctrl+F"));
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Open Outside"))) {
        script_help::make_facts(); // (VS Code's typings beside the file - round EDHINTS)
        if (has_draft()) {
            save();
        }
        std::string message;
        script_file::edit_script(&message);
        hud::get_message(message);
    }
    // (round QEDIT) the language the file is edited in - the other is made again from it on each save
    ImGui::SameLine();
    ImGui::BeginDisabled(has_draft());
    const st::Lang was = s.lang;
    st::Lang want = was;
    if (ImGui::RadioButton(lang::tr("Q"), was == st::Lang::kQ)) {
        want = st::Lang::kQ;
    }
    ImGui::SetItemTooltip("%s", lang::tr("Edit in Q, as THUG2 and THUGPRO modders write it"));
    ImGui::SameLine();
    if (ImGui::RadioButton(lang::tr("TypeScript"), was == st::Lang::kTs)) {
        want = st::Lang::kTs;
    }
    ImGui::SetItemTooltip("%s", lang::tr("Edit in TypeScript"));
    ImGui::EndDisabled();
    if (has_draft() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", lang::tr("Save first"));
    }
    if (want != was) {
        std::string message;
        if (script_file::set_language(want, &message)) {
            s.loaded = false; // (the other file read next frame)
        }
        hud::get_message(message);
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Delete"))) {
        s.asking_delete = true;
    }
    ImGui::SetItemTooltip("%s", lang::tr("Delete this level's script"));
    if (const script_rules::FileRegion* region = region_at_cursor(); region != nullptr && region->by_hand) {
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Write Again"))) {
            const std::string key = region->kind + " " + region->key;
            std::string message;
            script_file::take_back(key, &message);
            hud::get_message(message);
        }
        ImGui::SetItemTooltip("%s", lang::tr("Put the editor's version of this region back"));
    }
}

void ask_bar()
{
    PanelState& s = state();
    if (s.asking_delete) {
        // (round QEDIT) both languages' files and the compiled script go; the editor's blocks and goals stay in the
        // layout and are written into a new file
        gui::text_colored(ui_theme::kWarningColour, "%s", lang::tr("Delete this level's script? Your own code goes with it"));
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Delete"))) {
            std::string message;
            script_file::delete_script(&message);
            hud::get_message(message);
            s.drafts.erase(s.key);
            s.loaded = false;
            s.open = false;
            s.asking_delete = false;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Cancel"))) {
            s.asking_delete = false;
        }
        return;
    }
    if (!s.asking) {
        return;
    }
    gui::text_colored(ui_theme::kWarningColour, "%s", lang::tr("The file changed on disk"));
    ImGui::SameLine();
    if (ImGui::SmallButton(lang::tr("Reload"))) {
        show_text(s.asked, false);
        s.base = s.asked;
        s.asking = false;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(lang::tr("Keep Mine"))) {
        s.base = s.asked; // (the draft stays; saving writes it over the disk's)
        s.asking = false;
    }
}

} // namespace

void open()
{
    state().open = true;
    state().focus = true;
}

void toggle()
{
    if (state().open) {
        state().open = false;
    } else {
        open();
    }
}

void open_at_line(int line)
{
    open();
    state().go_line = std::max(0, line - 1);
}

void open_at_region(const std::string& region)
{
    open();
    state().go_region = region;
}

void edit_script()
{
    if (prefs::get_pull().script_outside_) {
        script_help::make_facts(); // (VS Code's typings beside the file - round EDHINTS)
        std::string message;
        script_file::edit_script(&message);
        hud::get_message(message);
        return;
    }
    open();
}

void regions_written(const std::string& disk_text, const std::vector<script_rules::Region>& regions, const std::string& header)
{
    PanelState& s = state();
    if (!s.loaded || s.key != layout::copy_key()) {
        return;
    }
    if (has_draft()) {
        const script_rules::Merged merged = script_rules::merge_file(s.text, regions, header);
        if (merged.ok) {
            show_text(merged.text, false);
        } // (a draft the merge refuses - a broken marker typed - stays as it is; the disk's change is asked about)
        if (!merged.ok) {
            return;
        }
    } else {
        show_text(disk_text, false);
    }
    s.base = disk_text;
    s.asking = false;
}

void region_taken_back(const std::string& region)
{
    PanelState& s = state();
    if (!has_draft()) {
        return;
    }
    std::string text = s.text;
    if (script_rules::drop_region(&text, region)) {
        show_text(text, false);
    }
}

void pane(float scale, ImFont* mono, ImFont* small_font)
{
    PanelState& s = state();
    if (!s.open) {
        s.focused = false;
        s.text_focused = false;
        return;
    }
    set_up();
    load();
    if (ui::app::place_floating(kWindow, false)) {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowSize(ImVec2(display.x * kFirstWidth, display.y * kFirstHeight), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(display.x * 0.5F, display.y * 0.5F), ImGuiCond_FirstUseEver, ImVec2(0.5F, 0.5F));
    }
    if (s.focus) {
        ImGui::SetNextWindowFocus();
    }
    bool open = true;
    if (!ImGui::Begin(kWindow, &open, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        s.open = open;
        s.focused = false;
        s.text_focused = false;
        return;
    }
    if (!s.loaded) {
        if (script_file::file_coming()) {
            // (round QEDIT) the language just switched: its file made from the other's
            gui::text_disabled("%s", s.lang == st::Lang::kQ ? lang::tr("Writing the script in Q...") : lang::tr("Writing the script in TypeScript..."));
            if (const script_file::Status& status = script_file::status(); status.failed) {
                gui::text_colored(ui_theme::kWarningColour, "%s", status.error.c_str());
            }
        } else {
            gui::text_disabled("%s", lang::tr("No level"));
        }
        ImGui::End();
        s.open = open;
        return;
    }
    look_at_disk();
    update_knowledge();
    check_draft();
    update_regions();
    toolbar();
    ask_bar();
    status_line(small_font);
    if (s.focus) {
        s.editor.SetFocus();
        s.focus = false;
    }
    go_where_asked();
    if (!s.take_back.empty()) {
        std::string message;
        script_file::take_back(s.take_back, &message);
        hud::get_message(message);
        s.take_back.clear();
    }
    if (script_editor::save_key(s.focused)) {
        save();
    }
    if (!s.completion.sources) {
        s.completion.sources = completion_sources;
    }
    ImGui::PushFont(mono);
    script_editor::frame(&s.editor, &s.completion, &s.assist, "##scripttext", &s.focused, &s.text_focused);
    s.rendered = true;
    ImGui::PopFont();
    if (s.focused) {
        // (typing goes to the panel: the editor's keys rest, as with its other text fields)
        ImGuiIO& io = ImGui::GetIO();
        io.WantCaptureKeyboard = true;
        io.WantTextInput = true;
    }
    s.text = s.editor.GetText();
    ImGui::End();
    s.open = open;
    if (!s.open) {
        script_editor::close_list(&s.completion);
    }
    draw_list(scale, mono, small_font);
}

} // namespace frontend::level_editor::script_panel
