#pragma once

#include <compare>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TextEditor.h"
#include "editor/level_editor_script_text.h"

// NOT ORIGINAL - the Script panel's text widget and how typing in it behaves (ours; round EDTYPING - the panel itself:
// level_editor_script_panel.h). ImGuiColorTextEdit draws the text, moves the cursor, selects, finds and keeps the
// undo history; the typing is ours, taken from the frame's keys before the widget sees them, after VS Code's defaults
// for TypeScript:
//   - brackets ( [ { and quotes " ' ` closed as they are typed - a bracket when the next character is a space, the
//     line's end or one of ;:.,=}])>` ; a quote likewise and not after a word character nor inside a string (' and `
//     not in a comment either) - and a closer typed over only where it was put in that way (and the cursor hasn't left
//     the pair); an escaped quote (an odd run of backslashes before it) is typed, never over. A closer put in this way and moved down by Enter is
//     still typed over from the line above it when only white space lies between (VS Code would type a second one:
//     ours keeps what was typed - `{`, Enter, the body, Enter, `}` gives one brace);
//   - Backspace in an empty pair put in that way takes both; in a line's indentation it goes back to the previous tab
//     stop;
//   - Enter keeps the line's indentation, one more after ( [ {, and between a pair the closer goes on a line of its
//     own below; the white space after the cursor goes, and a line left holding only indentation is left empty;
//   - a closer typed on a line of only white space moves the line to its opener's indentation;
//   - Tab: spaces to the next tab stop, or the lines indented when the selection spans lines (Shift+Tab, Ctrl+[ / ]:
//     out / in); Home: the first non-space, then column 1; Ctrl+/: line comments at the lines' least indentation;
//     Ctrl+Enter / Ctrl+Shift+Enter: a line below / above; Ctrl+Backspace / Ctrl+Delete: a word; a quote or bracket
//     typed over a selection wraps it; Ctrl+V / Shift+Insert: the clipboard's lines after the first at the cursor's
//     indentation (their own kept past the block's least), when the cursor stands in its line's indentation;
//   - typing is undone a run at a time (a word and the spaces after it), Backspaces likewise; redo replays a step in
//     its order (the widget's own replays it backwards - wrong for a step of more than one change).
// With several cursors (Alt+click, Ctrl+D) the widget types itself (no closing pairs), Enter and the indent keys are
// ours for every cursor. The completion list's keys (Up / Down / Enter / Tab / Escape) are taken first while it is open.
// The file has no tabs: columns and code points agree (the widget's columns are converted all the same).
// Proved headless by the editor's check program (src/editor/check/typing_checks.cpp), keys and characters fed to
// Dear ImGui frame by frame.
namespace frontend::level_editor::script_editor {

constexpr int kIndent = 4; // spaces a level of indentation (the files the editor writes)

// A place in the text: a line from 0 and a column in code points.
struct Pos {
    int line = 0;
    int index = 0;
    auto operator<=>(const Pos&) const = default;
};

class ScriptEditor : public TextEditor {
public:
    // The widget's options the typing needs (once, before any text).
    void set_up();
    // The text set (the history and the typing's state started afresh).
    void set_text(std::string_view text);

    // The frame's typing, before Render (in the window it is drawn in). `text_focused`: the text - not its find box -
    // had the keyboard last frame (text_has_focus after the last Render).
    void type(bool text_focused);
    // After Render, in the same window: whether the text has the keyboard (`id`: Render's).
    [[nodiscard]] static bool text_has_focus(const char* id);

    [[nodiscard]] int column_of(int line, int index) const;
    [[nodiscard]] int index_of(int line, int column) const;
    // The main cursor: its line and its column in code points.
    void cursor(int* line, int* index) const;
    [[nodiscard]] Pos main_cursor() const;
    // [line:index, end_line:end_index) replaced by `text` as one undo step; the cursor kept where it was in the text
    // around the change (inside it: at its end), the view's first line as it was (moved with the lines added above).
    void replace(int line, int index, int end_line, int end_index, std::string_view text);
    [[nodiscard]] float text_offset() const { return textOffset; }
    [[nodiscard]] ImVec2 glyph() const { return glyphSize; }
    [[nodiscard]] int first_line() const { return firstVisibleLine; }
    // (the checks': how many auto-closed pairs are being kept)
    [[nodiscard]] std::size_t pairs_kept() const { return pairs_.size(); }

private:
    enum class Group : uint8_t { kNone, kTyping, kDeleting };
    // An opener and the closer the typing put after it.
    struct Pair {
        Pos open, close;
        char32_t closer = 0;
    };
    using Step = std::shared_ptr<Transaction>;

    [[nodiscard]] std::u32string line_text(int line) const;
    [[nodiscard]] Coordinate coord(Pos at) const;
    [[nodiscard]] Pos pos(Coordinate at) const;
    [[nodiscard]] std::pair<std::size_t, const void*> version() const;
    [[nodiscard]] Step begin_step(Group group, bool* merged);
    void end_step(const Step& step, bool merged, Group group);
    // [from, to) replaced by `text` in `step`, the pairs moved with it; the inserted text's end.
    Pos edit(const Step& step, Pos from, Pos to, std::string_view text);
    void move_pairs(Pos from, Pos to, Pos end);
    void set_cursor(Pos at) { cursors.setCursor(coord(at)); }
    void set_selection(Pos start, Pos end) { cursors.setCursor(coord(start), coord(end)); }

    void type_char(char32_t c);
    bool type_over(char32_t c, Pos at, const Step& step, bool merged);
    void surround(char32_t opener);
    void new_line();
    void line_below(bool above);
    void insert_tab();
    void shift_lines(bool out);
    void toggle_comments();
    void backspace();
    void smart_home(bool select);
    void paste_text();
    void redo_in_order();
    // The lines the cursors' selections touch (a selection ending at column 0 not its last line).
    [[nodiscard]] std::vector<int> touched_lines() const;
    // Each cursor's ends moved by `delta(line, index)`.
    void move_cursors(const std::function<int(int line, int index)>& moved);

    std::vector<Pair> pairs_;
    Group group_ = Group::kNone;
    Pos group_end_;
    bool last_was_space_ = false;
    std::pair<std::size_t, const void*> left_version_{0, nullptr};
};

// --- completion -----------------------------------------------------------------------------------------------------

// The completion list's state. `sources` gives what completes a word (`fresh`: the list opening or moving to another
// word - the level's node names read again then).
struct Completion {
    bool listing = false;
    bool forced = false; // Ctrl+Space: shown with nothing typed
    script_text::Typed typed;
    int typed_line = 0;
    std::vector<script_text::Item> items;
    int chosen = 0;
    bool scroll_to_chosen = false;
    bool list_hovered = false;
    std::function<script_text::Sources(const script_text::Typed& typed, bool fresh)> sources;
};
void close_list(Completion* completion);
// The item put in place of the word typed; a command the file's own lines don't bind is bound on its cmd line.
void accept(ScriptEditor* editor, Completion* completion, const script_text::Item& item);

// One frame of the text: the list's keys, the typing, the widget (Render(`id`)), the list made again for what is typed
// now. `focused`: the panel's window (or a child) had the focus last frame; `text_focused`: the text itself
// (text_has_focus) - both left as they are after this frame.
void frame(ScriptEditor* editor, Completion* completion, const char* id, bool* focused, bool* text_focused);

} // namespace frontend::level_editor::script_editor
