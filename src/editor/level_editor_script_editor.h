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
#include "editor/level_editor_script_assist.h"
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
// Round EDTYPING2 (an independent VS Code user's test - typing_corpus_vscode.txt) put these in our layer too:
//   - words by VS Code's rule (script_text::word_left...: _ is a word's, a lone separator against a word is stepped
//     over): Ctrl+Left / Right (Shift: selecting), Ctrl+Backspace / Ctrl+Delete (at a line's start / end only the
//     line break - and the next line's indentation), Ctrl+D (the word at the cursor, then its next whole-word
//     occurrence as another cursor; Ctrl+Shift+L: all of them), a double click (and a triple one: the line) - the
//     widget's own word keys read past the line's end at column 1, its double click past a line's end too, and its
//     word stops at _;
//   - Up / Down / PageUp / PageDown keep the column they started from through shorter lines; Left / Right with a
//     selection go to its start / end; Escape: one cursor again, then no selection, the find box first;
//   - Enter indents after a line that leaves a bracket open (not only right after the opener), puts a closer that
//     follows the cursor one level back, and after a line that closes what a line above opened goes back to that
//     line's indentation (VS Code stays at the continuation's);
//   - lines: Alt+Up / Down move them, Shift+Alt+Up / Down copy them, Ctrl+Shift+K deletes them (the cursor's column
//     kept; the file's last line too - the widget's move joined it to its neighbour), Ctrl+L selects them;
//   - Ctrl+C / Ctrl+X with no selection take the whole line, and Ctrl+V puts such a line above the cursor's line;
//   - Delete pressed again and again is one undo step; a completion accepted keeps the auto-closed pairs it is in;
//   - Ctrl+F looks for the selected text (or the word at the cursor), F3 for the next, Shift+F3 the one before,
//     Ctrl+H opens the same box;
//     Ctrl+Up / Down scroll a line (the widget's went to the file's start / end).
// With several cursors (Ctrl+click, Ctrl+D) the typing is ours too, at each of them (edit_cursors; no closing pairs
// there) - the widget's own moves a later cursor's column for a change on another line, so a word typed at two
// cursors on two lines came out scattered. The completion list's keys (Up / Down / Enter / Tab / Escape) are taken first while it is open.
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
    // (round QEDIT) The text's language: what is a string (Q's "..." alone - its ' and ` close no pair), where a word
    // completes, what opens the signature (TypeScript: ( , {; Q: a space or = after a command).
    void set_lang(script_text::Lang lang) { lang_ = lang; }
    [[nodiscard]] script_text::Lang lang() const { return lang_; }

    // The frame's typing, before Render (in the window it is drawn in). `text_focused`: the text - not its find box -
    // had the keyboard last frame (text_has_focus after the last Render).
    void type(bool text_focused);
    // The find box's keys, before type(): Ctrl+F / Ctrl+H (the box, looking for the selection or the cursor's word),
    // F3 (the next), Escape (the box shut, the text focused). `panel_focused`: the text or its find box has the
    // keyboard.
    void find_keys(bool panel_focused, bool text_focused);
    // A double / triple click on the text taken before Render (`id`: Render's) - the word / the line selected, the
    // widget shown no click.
    void take_clicks(const char* id);
    // After Render, in the same window: whether the text has the keyboard (`id`: Render's).
    [[nodiscard]] static bool text_has_focus(const char* id);
    // (round EDHINTS) After Render, in the same window: the place of the text under the mouse (false: the mouse isn't
    // over the text), and where a place of the text is on the screen (its top left; false: the widget isn't drawn).
    [[nodiscard]] bool place_under_mouse(const char* id, Pos* at) const;
    [[nodiscard]] bool screen_of(const char* id, Pos at, ImVec2* screen) const;

    [[nodiscard]] int column_of(int line, int index) const;
    [[nodiscard]] int index_of(int line, int column) const;
    // The main cursor: its line and its column in code points.
    void cursor(int* line, int* index) const;
    [[nodiscard]] Pos main_cursor() const;
    // [line:index, end_line:end_index) replaced by `text` as one undo step; the cursor kept where it was in the text
    // around the change (inside it: at its end), the view's first line as it was (moved with the lines added above).
    // `same_step`: part of the last undo step (a second change of one action).
    void replace(int line, int index, int end_line, int end_index, std::string_view text, bool same_step = false);
    [[nodiscard]] float text_offset() const { return textOffset; }
    [[nodiscard]] ImVec2 glyph() const { return glyphSize; }
    [[nodiscard]] int first_line() const { return firstVisibleLine; }
    // The main cursor's selected text (empty: none).
    [[nodiscard]] std::string selected_text() const;
    // (the checks': how many auto-closed pairs are being kept)
    [[nodiscard]] std::size_t pairs_kept() const { return pairs_.size(); }

private:
    enum class Group : uint8_t { kNone, kTyping, kDeleting, kDeletingOn };
    // An opener and the closer the typing put after it.
    struct Pair {
        Pos open, close;
        char32_t closer = 0;
    };
    using Step = std::shared_ptr<Transaction>;
    // One cursor's change (edit_cursors): [from, to) replaced by `text`; the cursor left at the text's end, or at `at`.
    struct CursorEdit {
        Pos from, to;
        std::string text;
        Pos at;
        bool at_end = true;
    };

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

    void edit_cursors(const Step& step, const std::function<bool(Pos from, Pos to, CursorEdit* change)>& make);
    void type_char(char32_t c);
    void type_char_all(char32_t c);
    void delete_all(bool on);
    void paste_all();
    bool type_over(char32_t c, Pos at, const Step& step, bool merged);
    void surround(char32_t opener);
    void new_line();
    void line_below(bool above);
    void insert_tab();
    void shift_lines(bool out);
    void toggle_comments();
    void backspace();
    void delete_on();
    void delete_word(bool right);
    void move_word(bool right, bool select);
    void move_vertical(int lines, bool page, bool select);
    void move_lines(bool down);
    void copy_lines(bool down);
    void delete_lines();
    void select_lines();
    void next_occurrence();
    void all_occurrences();
    void find_previous();
    void copy_line(bool cut);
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
    Pos column_at_{.line = -1, .index = -1}; // where the last Up / Down left the cursor
    int column_ = 0;                         // and the column those keep
    std::string line_clip_;                  // the clipboard's text when it is a line copied with no selection
    std::string occurrence_word_;            // the word Ctrl+D selected from a bare cursor (its next ones: whole words)
    script_text::Lang lang_ = script_text::Lang::kTs;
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

// --- help (round EDHINTS) -------------------------------------------------------------------------------------------

// The help beside the typing, after VS Code's: signature help (opened by typing ( or , in a known command's call and
// by Ctrl+Shift+Space, followed while the cursor stays in the call, closed by Escape or leaving it - the call's
// fields, the one being typed marked), hover (the mouse resting on a command, script, field or N. name; Ctrl+K Ctrl+I
// at the cursor; Escape closes it) and a call's field names in the completion list (a key typed in the { } given to a
// known command). What a call is and what a word is: `syntax` (script_assist::Syntax - TypeScript's now, Q's later);
// what is known: `knowledge`. Unset: no help.
constexpr double kHoverDelay = 0.4; // seconds the mouse rests before the hover shows
struct Assist {
    const script_assist::Syntax* syntax = nullptr;
    std::function<const script_assist::Knowledge&()> knowledge;
    bool signature_open = false;
    int call_line = -1, call_column = -1; // the call's ( the help is of
    bool chord = false;                   // Ctrl+K pressed: Ctrl+I shows the hover at the cursor
    bool keyboard_hover = false;
    Pos keyboard_at;
    Pos mouse_at{.line = -1, .index = -1}; // the word the mouse rests on
    double mouse_since = 0.0;
    // what was drawn this frame (the checks read it): the signature's pieces and lines, the hover's lines
    script_assist::Signature signature;
    std::vector<std::string> hover;
};
void close_help(Assist* assist);
// Ctrl+S (not with Alt: AltGr+S types) pressed this frame while `focused` - the panel saves.
[[nodiscard]] bool save_key(bool focused);
// The item put in place of the word typed; a command the file's own lines don't bind is bound on its cmd line.
void accept(ScriptEditor* editor, Completion* completion, const script_text::Item& item);

// One frame of the text: the list's keys, the typing, the widget (Render(`id`)), the list made again for what is typed
// now. `focused`: the panel's window (or a child) had the focus last frame; `text_focused`: the text itself
// (text_has_focus) - both left as they are after this frame.
// `assist` (round EDHINTS): the help, drawn after the text (null: none).
void frame(ScriptEditor* editor, Completion* completion, Assist* assist, const char* id, bool* focused, bool* text_focused);

} // namespace frontend::level_editor::script_editor
