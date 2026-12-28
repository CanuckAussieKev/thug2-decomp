// NOT ORIGINAL - the level editor's Script panel (level_editor_script_panel.h).

#include "editor/level_editor_script_panel.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "TextEditor.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_prefs.h"
#include "editor/level_editor_script.h"
#include "editor/level_editor_script_text.h"
#include "editor/level_editor_ui_app.h"
#include "editor/level_editor_ui_theme.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/script/script_tables.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "platform/run_log.h"
#include "platform/sdl_time.h"

namespace frontend::level_editor::script_panel {

namespace {

namespace st = script_text;

constexpr const char* kWindow = "Script###scriptpanel";
constexpr uint32_t kLookEveryMs = 500;      // the file looked at twice a second (as the watcher does)
constexpr std::size_t kMostItems = 40;      // completion's list
constexpr int kListRows = 10;               // its rows shown before it scrolls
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

// The widget with what the panel needs of it: positions in code points, an undoable change anywhere that keeps the
// cursor where it was in the text, and where the text is drawn.
class ScriptEditor : public TextEditor {
public:
    [[nodiscard]] int column_of(int line, int index) const
    {
        if (line < 0 || line >= document.lineCount()) {
            return 0;
        }
        return document.getColumn(line, static_cast<std::size_t>(std::max(index, 0)));
    }
    [[nodiscard]] int index_of(int line, int column) const
    {
        if (line < 0 || line >= document.lineCount()) {
            return 0;
        }
        return static_cast<int>(document.getIndex(document.at(static_cast<std::size_t>(line)), column));
    }
    // The main cursor: its line and its column in code points.
    void cursor(int* line, int* index) const
    {
        int column = 0;
        GetMainCursor(*line, column);
        *index = index_of(*line, column);
    }
    // [line:index, end_line:end_index) replaced by `text` as one undo step; the cursor kept where it was in the text
    // around the change (inside it: at its end), the view's first line as it was (moved with the lines added above).
    void replace(int line, int index, int end_line, int end_index, std::string_view text)
    {
        const Coordinate start = document.normalizeCoordinate(Coordinate(line, column_of(line, index)));
        const Coordinate end = document.normalizeCoordinate(Coordinate(end_line, column_of(end_line, end_index)));
        const Coordinate was = cursors.getMain().getInteractiveEnd();
        const int first = firstVisibleLine;
        auto transaction = startTransaction();
        if (start != end) {
            deleteText(transaction, start, end);
        }
        const Coordinate new_end = insertText(transaction, start, text);
        Coordinate moved = was;
        if (was >= end) {
            if (was.line == end.line) {
                moved = Coordinate(new_end.line, new_end.column + (was.column - end.column));
            } else {
                moved.line += new_end.line - end.line;
            }
        } else if (was > start) {
            moved = new_end;
        }
        cursors.setCursor(document.normalizeCoordinate(moved));
        endTransaction(transaction);
        const int shift = end.line < first ? new_end.line - end.line : 0;
        ScrollToLine(std::max(0, first + shift), Scroll::alignTop);
    }
    [[nodiscard]] float text_offset() const { return textOffset; }
    [[nodiscard]] ImVec2 glyph() const { return glyphSize; }
    [[nodiscard]] int first_line() const { return firstVisibleLine; }
};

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
    TextEditor::Language language;
    st::Words words;
    st::Context context;          // (the colouring's: the line being coloured)
    uintptr_t context_line = 0;
    const ImWchar* context_at = nullptr;
    std::string regions_of;       // the text the regions are of
    std::vector<script_rules::FileRegion> regions;
    std::string markers_of;       // what the markers were made of
    // where the text is: the child window's origin with its scroll (noted by the gutter's decorator)
    ImVec2 origin{};
    // completion
    bool listing = false;
    bool forced = false; // Ctrl+Space: shown with nothing typed
    st::Typed typed;
    int typed_line = 0;
    std::vector<st::Item> items;
    int chosen = 0;
    bool scroll_to_chosen = false;
    std::vector<std::string> nodes;    // the level's node names (read as the list opens)
    bool list_hovered = false;
    std::vector<std::string> commands; // the game's (read once)
    std::map<std::string, std::string> hints;
    bool commands_read = false;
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
    const std::size_t length = std::max<std::size_t>(1, st::next_token(rest, s.words, &s.context, &tok));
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
    // (the parameters, where tools/qbjs/types.ts wrote them for this game folder - docs/qb-ts.md "Types")
    std::string dts;
    if (fs::read_text(game_folder_path("thug2-decomp-ts\\types\\commands.d.ts"), &dts)) {
        s.hints = st::parse_command_hints(dts);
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
    editor.SetPalette(palette);
    editor.SetTabSize(4);
    editor.SetShowWhitespacesEnabled(false);
    editor.SetShowScrollbarMiniMapEnabled(true);
    editor.SetLanguage(&s.language);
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

// The panel's text set to `text`: as one change of the lines that differ (the cursor and the view kept, undo can
// take it back), or all at once the first time.
void show_text(const std::string& text, bool first)
{
    PanelState& s = state();
    if (first || !s.rendered) {
        s.editor.SetText(text);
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
    if (s.loaded && key == s.key) {
        return;
    }
    if (s.loaded && has_draft()) {
        s.drafts[s.key] = {.base = s.base, .text = s.text}; // (another copy's draft, kept while the editor runs)
    }
    s.loaded = false;
    s.asking = false;
    s.key = key;
    s.path = script_file::ts_path();
    if (s.path.empty()) {
        return;
    }
    std::string disk;
    if (!fs::read_text(s.path, &disk)) {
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
        const std::set<std::string> bound = st::bound_names(s.text);
        if (bound != s.words.bound) {
            s.words.bound = bound;
            s.editor.SetLanguage(&s.language); // (coloured again: what is a command changed)
        }
    }
    // The compile's fault on its line, the endless loops on theirs.
    const script_file::Status& status = script_file::status();
    std::string made = std::to_string(status.failed ? status.line : 0) + status.error;
    for (const std::string& loop : status.endless) {
        made += "|" + loop;
    }
    if (made == s.markers_of) {
        return;
    }
    s.markers_of = made;
    s.editor.ClearMarkers();
    if (status.failed && status.line > 0) {
        s.editor.AddMarker(status.line - 1, kErrorLine, kErrorText, status.error, status.error);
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

void close_list()
{
    state().list_hovered = false;
    state().listing = false;
    state().forced = false;
    state().items.clear();
}

// The list made again for what is typed at the cursor now (closed when nothing completes it): opened by typing a
// word (`typed_now`) or Ctrl+Space (`forced`), kept while the cursor stays in the same word.
void refresh_list(bool forced, bool typed_now)
{
    PanelState& s = state();
    int line = 0;
    int index = 0;
    s.editor.cursor(&line, &index);
    const st::Typed typed = st::typed_at(s.editor.GetLineText(line), index);
    const bool still = s.listing && line == s.typed_line && typed.start == s.typed.start;
    const bool keep_empty = forced || typed.where == st::Where::kNode || (still && s.forced);
    if (typed.where == st::Where::kNone || (!still && !forced && !typed_now) || (typed.prefix.empty() && !keep_empty)) {
        close_list();
        return;
    }
    st::Sources sources;
    sources.commands = s.commands;
    sources.scripts = script_rules::script_names(s.text);
    if (typed.where == st::Where::kNode) {
        if (!still || s.nodes.empty()) {
            s.nodes = node_names();
        }
        sources.nodes = s.nodes;
    }
    sources.bound = s.words.bound;
    sources.hints = &s.hints;
    s.items = st::complete(typed, sources, kMostItems);
    if (s.items.empty()) {
        close_list();
        return;
    }
    if (!still) {
        s.chosen = 0;
    }
    s.chosen = std::clamp(s.chosen, 0, static_cast<int>(s.items.size()) - 1);
    s.listing = true;
    s.forced = forced || (still && s.forced);
    s.typed = typed;
    s.typed_line = line;
}

// The chosen item put in place of the word typed; a command the file doesn't bind yet bound on its own cmd line.
void accept(const st::Item& item)
{
    PanelState& s = state();
    int line = 0;
    int index = 0;
    s.editor.cursor(&line, &index);
    s.editor.replace(line, s.typed.start, line, index, item.label);
    if (item.needs_binding) {
        st::Edit edit;
        if (st::add_binding(s.editor.GetText(), item.label, &edit)) {
            s.editor.replace(edit.line, edit.column, edit.end_line, edit.end_column, edit.text);
        }
    }
    s.text = s.editor.GetText();
    close_list();
    s.editor.SetFocus();
}

// Before the widget sees the frame's keys: the list's own (Up / Down / Enter / Tab / Escape) taken from it.
bool list_keys()
{
    PanelState& s = state();
    if (!s.listing || !s.focused) {
        return false;
    }
    const auto count = static_cast<int>(s.items.size());
    bool accept_now = false;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        s.chosen = (s.chosen + 1) % count;
        s.scroll_to_chosen = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
        s.chosen = (s.chosen + count - 1) % count;
        s.scroll_to_chosen = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
               ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
        accept_now = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        close_list();
    }
    const ImGuiID owner = ImGui::GetID("##scriptcomplete");
    for (const ImGuiKey key : {ImGuiKey_DownArrow, ImGuiKey_UpArrow, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Tab, ImGuiKey_Escape}) {
        ImGui::SetKeyOwner(key, owner, ImGuiInputFlags_LockThisFrame);
    }
    return accept_now;
}

void draw_list(float scale, ImFont* mono, ImFont* small_font)
{
    PanelState& s = state();
    if (!s.listing || s.items.empty()) {
        return;
    }
    const ImVec2 glyph = s.editor.glyph();
    const float x = s.origin.x + s.editor.text_offset() + (static_cast<float>(s.editor.column_of(s.typed_line, s.typed.start)) * glyph.x);
    const float y = s.origin.y + (static_cast<float>(s.typed_line + 1) * glyph.y);
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0F, 0.0F), ImVec2(FLT_MAX, glyph.y * static_cast<float>(kListRows) + (ImGui::GetStyle().WindowPadding.y * 2.0F)));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin("##scriptcomplete", nullptr, flags)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        s.list_hovered = ImGui::IsWindowHovered();
        ImGui::PushFont(mono);
        const st::Item* picked = nullptr;
        for (int i = 0; i < static_cast<int>(s.items.size()); ++i) {
            const st::Item& item = core::at(s.items, static_cast<std::size_t>(i));
            ImGui::PushID(i);
            const char* tag = item.kind == st::ItemKind::kNode ? "N" : item.kind == st::ItemKind::kScript ? "S" : "C";
            gui::text_disabled("%s", tag);
            ImGui::SameLine();
            if (ImGui::Selectable(item.label.c_str(), i == s.chosen, ImGuiSelectableFlags_None)) {
                picked = &item;
            }
            if (i == s.chosen && s.scroll_to_chosen) {
                ImGui::SetScrollHereY();
                s.scroll_to_chosen = false;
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
        if (picked != nullptr) {
            const st::Item copy = *picked;
            accept(copy);
        }
    }
    ImGui::End();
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
    if (status.compiling) {
        gui::text_disabled("%s", lang::tr("Compiling..."));
    } else if (status.failed) {
        const std::string where = status.line > 0 ? std::string(lang::tr("Line")) + " " + std::to_string(status.line) + ": " : std::string();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kErrorLine));
        ImGui::TextUnformatted((where + status.error).c_str());
        ImGui::PopStyleColor();
        if (status.line > 0 && ImGui::IsItemClicked()) {
            go_to_line(status.line - 1);
        }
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
        if (has_draft()) {
            save();
        }
        std::string message;
        script_file::edit_script(&message);
        hud::get_message(message);
    }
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
        return;
    }
    if (!s.loaded) {
        gui::text_disabled("%s", lang::tr("No level"));
        ImGui::End();
        s.open = open;
        return;
    }
    look_at_disk();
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
    // The frame's typing, before the widget takes it: Ctrl+Space (the list, the space not typed), whether a word goes on.
    ImGuiIO& io = ImGui::GetIO();
    bool typed_word = false;
    bool typed_other = false;
    bool ctrl_space = false;
    if (s.focused) {
        ctrl_space = io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Space, false);
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
            const auto c = static_cast<char32_t>(io.InputQueueCharacters[i]);
            if (st::is_word_char(c) || c == U'.') {
                typed_word = true;
            } else {
                typed_other = true;
            }
        }
        if (ctrl_space) {
            io.InputQueueCharacters.resize(0); // (no space typed: Ctrl+Space is the list's)
            typed_other = false;
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) {
            save();
        }
    }
    const bool accept_now = list_keys();
    if (accept_now && !s.items.empty()) {
        accept(core::at(s.items, static_cast<std::size_t>(std::clamp(s.chosen, 0, static_cast<int>(s.items.size()) - 1))));
    }
    ImGui::PushFont(mono);
    s.editor.Render("##scripttext", ImVec2(0.0F, 0.0F), false);
    s.rendered = true;
    ImGui::PopFont();
    s.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (s.focused) {
        // (typing goes to the panel: the editor's keys rest, as with its other text fields)
        io.WantCaptureKeyboard = true;
        io.WantTextInput = true;
    }
    s.text = s.editor.GetText();
    if (ctrl_space || (typed_word && !typed_other) || (s.listing && !typed_other)) {
        refresh_list(ctrl_space, typed_word);
    } else if (typed_other) {
        close_list();
    }
    if (!s.focused && !s.list_hovered) {
        close_list(); // (the focus gone elsewhere)
    }
    ImGui::End();
    s.open = open;
    if (!s.open) {
        close_list();
    }
    draw_list(scale, mono, small_font);
}

} // namespace frontend::level_editor::script_panel
