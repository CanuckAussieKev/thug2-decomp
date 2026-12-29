// NOT ORIGINAL - the Script panel's text widget and its typing (level_editor_script_editor.h).

#include "editor/level_editor_script_editor.h"

#include <algorithm>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace frontend::level_editor::script_editor {

namespace {

namespace st = script_text;

constexpr std::size_t kMostItems = 40; // the completion list's

char32_t closer_of(char32_t opener)
{
    switch (opener) {
    case U'(':
        return U')';
    case U'[':
        return U']';
    case U'{':
        return U'}';
    case U'"':
    case U'\'':
    case U'`':
        return opener;
    default:
        return 0;
    }
}
bool is_bracket_opener(char32_t c) { return c == U'(' || c == U'[' || c == U'{'; }
bool is_bracket_closer(char32_t c) { return c == U')' || c == U']' || c == U'}'; }
bool is_quote(char32_t c) { return c == U'"' || c == U'\'' || c == U'`'; }
bool is_blank(char32_t c) { return c == U' ' || c == U'\t'; }
// What may follow the cursor for a pair to be closed (TypeScript's autoCloseBefore in VS Code; the line's end too).
bool closes_before(char32_t next) { return next == 0 || is_blank(next) || std::u32string_view(U";:.,=}])>`").find(next) != std::u32string_view::npos; }

// Whether the character at `index` is escaped: an odd run of backslashes before it.
bool escaped(std::u32string_view line, std::size_t index)
{
    std::size_t run = 0;
    while (run < index && line.at(index - run - 1) == U'\\') {
        ++run;
    }
    return run % 2 == 1;
}

std::size_t leading_blanks(std::u32string_view line)
{
    std::size_t n = 0;
    while (n < line.size() && is_blank(line.at(n))) {
        ++n;
    }
    return n;
}
bool all_blank(std::u32string_view text) { return leading_blanks(text) == text.size(); }

std::string utf8(std::u32string_view text) { return st::to_utf8(text); }
std::string spaces(std::size_t n) { return std::string(n, ' '); }

} // namespace

// --- the widget's helpers ---------------------------------------------------------------------------------------------

void ScriptEditor::set_up()
{
    SetTabSize(kIndent);
    // (closing pairs and indenting are the typing's own - type(); the widget's would close a pair it then forgets on
    // the next key, and indents with tabs)
    SetCompletePairedGlyphs(false);
    SetAutoIndentEnabled(false);
}

void ScriptEditor::set_text(std::string_view text)
{
    SetText(text);
    pairs_.clear();
    group_ = Group::kNone;
    left_version_ = version();
}

int ScriptEditor::column_of(int line, int index) const
{
    if (line < 0 || line >= document.lineCount()) {
        return 0;
    }
    return document.getColumn(line, static_cast<std::size_t>(std::max(index, 0)));
}

int ScriptEditor::index_of(int line, int column) const
{
    if (line < 0 || line >= document.lineCount()) {
        return 0;
    }
    return static_cast<int>(document.getIndex(document.at(static_cast<std::size_t>(line)), column));
}

void ScriptEditor::cursor(int* line, int* index) const
{
    int column = 0;
    GetMainCursor(*line, column);
    *index = index_of(*line, column);
}

Pos ScriptEditor::main_cursor() const
{
    Pos at;
    cursor(&at.line, &at.index);
    return at;
}

void ScriptEditor::replace(int line, int index, int end_line, int end_index, std::string_view text)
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

std::u32string ScriptEditor::line_text(int line) const
{
    std::u32string out;
    if (line < 0 || line >= document.lineCount()) {
        return out;
    }
    for (const Glyph& glyph : document.at(static_cast<std::size_t>(line))) {
        out.push_back(static_cast<char32_t>(glyph.codepoint));
    }
    return out;
}

TextEditor::Coordinate ScriptEditor::coord(Pos at) const { return document.normalizeCoordinate(Coordinate(at.line, column_of(at.line, at.index))); }

Pos ScriptEditor::pos(Coordinate at) const { return {.line = at.line, .index = index_of(at.line, at.column)}; }

// The history's place: another change (the widget's own keys, undo, a paste, the panel's) moves it.
std::pair<std::size_t, const void*> ScriptEditor::version() const
{
    const std::size_t undo = transactions.getUndoIndex();
    return {undo, undo > 0 ? core::at(transactions, undo - 1).get() : nullptr};
}

bool ScriptEditor::text_has_focus(const char* id)
{
    const ImGuiWindow* nav = ImGui::GetCurrentContext()->NavWindow;
    return nav != nullptr && nav->ChildId == ImGui::GetID(id);
}

// --- undo steps -------------------------------------------------------------------------------------------------------

// A change goes into the last undo step when it goes on from it: the same kind (typing, deleting), at the place the
// last one left the cursor, nothing else changed since (and nothing to redo).
ScriptEditor::Step ScriptEditor::begin_step(Group group, bool* merged)
{
    *merged = group != Group::kNone && group == group_ && main_cursor() == group_end_ && version() == left_version_ &&
              !transactions.canRedo() && transactions.getUndoIndex() > 0 && !cursors.hasMultiple();
    if (*merged) {
        return core::at(transactions, transactions.getUndoIndex() - 1);
    }
    return startTransaction();
}

void ScriptEditor::end_step(const Step& step, bool merged, Group group)
{
    if (merged) {
        cursors.update();
        step->setAfterState(cursors);
    } else {
        endTransaction(step);
    }
    group_ = group;
    group_end_ = main_cursor();
    left_version_ = version();
}

Pos ScriptEditor::edit(const Step& step, Pos from, Pos to, std::string_view text)
{
    const Coordinate a = coord(from);
    const Coordinate b = coord(to);
    if (a != b) {
        deleteText(step, a, b);
    }
    const Coordinate end = text.empty() ? a : insertText(step, a, text);
    const Pos after = pos(end);
    move_pairs(from, to, after);
    return after;
}

// The pairs after an edit of [from, to) whose text now ends at `end`: those before it kept, those after moved, those
// it took a bracket of forgotten.
void ScriptEditor::move_pairs(Pos from, Pos to, Pos end)
{
    auto moved = [&](Pos p, bool* gone) {
        if (p < from) {
            return p;
        }
        if (p < to) {
            *gone = true;
            return p;
        }
        if (p.line == to.line) {
            return Pos{.line = end.line, .index = end.index + (p.index - to.index)};
        }
        return Pos{.line = p.line + (end.line - to.line), .index = p.index};
    };
    std::erase_if(pairs_, [&](Pair& pair) {
        bool gone = false;
        pair.open = moved(pair.open, &gone);
        pair.close = moved(pair.close, &gone);
        return gone;
    });
}

// --- the frame's typing -----------------------------------------------------------------------------------------------

void ScriptEditor::type(bool text_focused)
{
    // (a change the typing didn't make - or a second cursor - and it no longer knows where its pairs are)
    if (version() != left_version_ || cursors.hasMultiple()) {
        pairs_.clear();
        group_ = Group::kNone;
        left_version_ = version();
    }
    // a pair is kept while the cursor stays inside it (after the opener, up to the closer)
    const Pos at = main_cursor();
    std::erase_if(pairs_, [&](const Pair& pair) { return !(pair.open < at && at <= pair.close); });
    if (!text_focused || IsReadOnlyEnabled()) {
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = ImGui::IsKeyDown(ImGuiMod_Ctrl);
    const bool shift = ImGui::IsKeyDown(ImGuiMod_Shift);
    const bool alt = ImGui::IsKeyDown(ImGuiMod_Alt);
    const bool single = !cursors.hasMultiple();
    const ImGuiID owner = ImGui::GetID("##scripttyping");
    // A key the typing takes: pressed now (repeats too), and the widget doesn't see it this frame.
    auto take = [&](ImGuiKey key) {
        if (!ImGui::IsKeyPressed(key, true)) {
            return false;
        }
        ImGui::SetKeyOwner(key, owner, ImGuiInputFlags_LockThisFrame);
        return true;
    };
    if (!ctrl && !alt && (take(ImGuiKey_Enter) || take(ImGuiKey_KeypadEnter))) {
        new_line();
    } else if (ctrl && !alt && (take(ImGuiKey_Enter) || take(ImGuiKey_KeypadEnter))) {
        line_below(shift);
    } else if (!ctrl && !alt && take(ImGuiKey_Tab)) {
        if (shift) {
            shift_lines(true);
        } else {
            insert_tab();
        }
    } else if (ctrl && !alt && !shift && take(ImGuiKey_RightBracket)) {
        shift_lines(false);
    } else if (ctrl && !alt && !shift && take(ImGuiKey_LeftBracket)) {
        shift_lines(true);
    } else if (ctrl && !alt && !shift && take(ImGuiKey_Slash)) {
        toggle_comments();
    } else if (ctrl && !alt && ((!shift && take(ImGuiKey_Y)) || (shift && take(ImGuiKey_Z)))) {
        redo_in_order();
    } else if (ctrl && !alt && !shift && take(ImGuiKey_Backspace)) {
        handleBackspace(true);
    } else if (ctrl && !alt && !shift && take(ImGuiKey_Delete)) {
        handleDelete(true);
    } else if (single && !ctrl && !alt && take(ImGuiKey_Backspace)) {
        backspace();
    } else if (single && !ctrl && !alt && take(ImGuiKey_Home)) {
        smart_home(shift);
    } else if (single && ((ctrl && !shift && !alt && take(ImGuiKey_V)) || (shift && !ctrl && !alt && take(ImGuiKey_Insert)))) {
        paste_text();
    }
    // The characters (several cursors: the widget's own typing).
    if (single && !io.InputQueueCharacters.empty()) {
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
            const auto c = static_cast<char32_t>(io.InputQueueCharacters[i]);
            if (c >= U' ' && c != 0x7F) {
                type_char(c);
            }
        }
        io.InputQueueCharacters.resize(0);
    }
    left_version_ = version();
}

void ScriptEditor::type_char(char32_t c)
{
    const bool had_selection = cursors.getMain().hasSelection();
    if (had_selection && closer_of(c) != 0 && !is_bracket_closer(c)) {
        surround(c);
        return;
    }
    // A run of typing is one undo step: a word, then the spaces after it (a word after a space starts the next).
    const bool space = is_blank(c);
    const bool new_word = !space && last_was_space_;
    bool merged = false;
    const Step step = begin_step(new_word || had_selection ? Group::kNone : Group::kTyping, &merged);
    last_was_space_ = space;
    Pos at = main_cursor();
    if (had_selection) {
        at = edit(step, pos(cursors.getMain().getSelectionStart()), pos(cursors.getMain().getSelectionEnd()), "");
        set_cursor(at);
    } else if (type_over(c, at, step, merged)) {
        return;
    }
    const std::u32string line = line_text(at.line);
    const auto index = static_cast<std::size_t>(at.index);
    const char32_t next = index < line.size() ? line.at(index) : 0;
    const char32_t before = index > 0 ? line.at(index - 1) : 0;
    bool pair = false;
    if (!IsOverwriteEnabled() && is_bracket_opener(c)) {
        pair = closes_before(next);
    } else if (!IsOverwriteEnabled() && is_quote(c) && closes_before(next) && !st::is_word_char(before) && !escaped(line, index)) {
        const st::Inside inside = st::inside_at(GetText(), at.line, at.index);
        pair = inside == st::Inside::kCode || (inside == st::Inside::kComment && c == U'"');
    }
    if (pair) {
        const char32_t closer = closer_of(c);
        edit(step, at, at, utf8(std::u32string{c, closer}));
        pairs_.push_back({.open = at, .close = {.line = at.line, .index = at.index + 1}, .closer = closer});
        set_cursor({.line = at.line, .index = at.index + 1});
        end_step(step, merged, Group::kTyping);
        return;
    }
    if (IsOverwriteEnabled() && index < line.size()) {
        edit(step, at, {.line = at.line, .index = at.index + 1}, "");
    }
    Pos end = edit(step, at, at, utf8(std::u32string(1, c)));
    // A closer typed on a line of only white space: the line at its opener's indentation.
    if (is_bracket_closer(c) && all_blank(std::u32string_view(line).substr(0, index))) {
        const int opener = st::opener_line(GetText(), at.line, at.index);
        const std::size_t want = opener >= 0 ? leading_blanks(line_text(opener)) : (index >= kIndent ? index - kIndent : 0);
        if (want != index) {
            edit(step, {.line = at.line, .index = 0}, {.line = at.line, .index = static_cast<int>(index)}, spaces(want));
            end = {.line = at.line, .index = static_cast<int>(want) + 1};
        }
    }
    set_cursor(end);
    end_step(step, merged, Group::kTyping);
}

// The closer an auto-closed pair put at the cursor, typed over (the cursor steps past it); or one Enter moved below
// with only white space between - the lines between go (or the white space, after text on the cursor's line) and the
// cursor goes past it. An escaped quote (an odd run of backslashes before it) is typed, never over.
bool ScriptEditor::type_over(char32_t c, Pos at, const Step& step, bool merged)
{
    const std::u32string line = line_text(at.line);
    const auto index = static_cast<std::size_t>(at.index);
    if (is_quote(c) && escaped(line, index)) {
        return false;
    }
    for (auto pair = pairs_.begin(); pair != pairs_.end(); ++pair) {
        if (pair->closer == c && pair->close == at) {
            pairs_.erase(pair);
            set_cursor({.line = at.line, .index = at.index + 1});
            end_step(step, merged, Group::kTyping);
            return true;
        }
    }
    if (!is_bracket_closer(c)) {
        return false;
    }
    // the nearest kept closer of this kind below, white space only between
    const Pair* nearest = nullptr;
    for (const Pair& pair : pairs_) {
        if (pair.closer == c && pair.close.line > at.line && (nearest == nullptr || pair.close < nearest->close)) {
            nearest = &pair;
        }
    }
    if (nearest == nullptr || !all_blank(std::u32string_view(line).substr(index))) {
        return false;
    }
    for (int k = at.line + 1; k < nearest->close.line; ++k) {
        if (!all_blank(line_text(k))) {
            return false;
        }
    }
    const Pos close = nearest->close;
    if (!all_blank(std::u32string_view(line_text(close.line)).substr(0, static_cast<std::size_t>(close.index)))) {
        return false;
    }
    std::erase_if(pairs_, [&](const Pair& pair) { return pair.close == close; });
    const bool blank_line = all_blank(line);
    if (blank_line) {
        edit(step, {.line = at.line, .index = 0}, {.line = close.line, .index = 0}, "");
        set_cursor({.line = at.line, .index = close.index + 1});
    } else {
        edit(step, at, close, "");
        set_cursor({.line = at.line, .index = at.index + 1});
    }
    end_step(step, merged, Group::kTyping);
    return true;
}

// A quote or bracket typed over a selection: the selection wrapped, still selected inside.
void ScriptEditor::surround(char32_t opener)
{
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    const Cursor& main = cursors.getMain();
    const Pos start = pos(main.getSelectionStart());
    Pos end = pos(main.getSelectionEnd());
    edit(step, end, end, utf8(std::u32string(1, closer_of(opener))));
    edit(step, start, start, utf8(std::u32string(1, opener)));
    if (end.line == start.line) {
        ++end.index;
    }
    set_selection({.line = start.line, .index = start.index + 1}, end);
    end_step(step, merged, Group::kNone);
}

// Enter, at every cursor: the line's indentation kept (one more after an opener), the closer of a pair the cursor is
// between on a line of its own below, the white space after the cursor gone, a line left with only indentation left
// empty.
void ScriptEditor::new_line()
{
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    for (auto cursor = cursors.begin(); cursor < cursors.end(); ++cursor) {
        Coordinate start = cursor->getSelectionStart();
        if (cursor->hasSelection()) {
            const Coordinate end = cursor->getSelectionEnd();
            const Pos from = pos(start);
            edit(step, from, pos(end), "");
            start = coord(from);
            cursors.adjustForDelete(cursor, start, end);
        }
        const Pos at = pos(start);
        const std::u32string line = line_text(at.line);
        const auto index = static_cast<std::size_t>(at.index);
        const std::u32string_view before = std::u32string_view(line).substr(0, index);
        std::size_t after = index; // (the white space after the cursor goes)
        while (after < line.size() && is_blank(line.at(after))) {
            ++after;
        }
        std::size_t indent = leading_blanks(line);
        std::size_t cut = before.size(); // (and the white space before it, but for a line's indentation)
        while (cut > 0 && is_blank(before.at(cut - 1))) {
            --cut;
        }
        bool opens = false;
        bool closes = false;
        if (cut == 0) {
            // In the line's indentation: the line left behind is empty, the new one has the indentation (the cursor's
            // column on a line of only white space).
            indent = after == line.size() ? index : indent;
        } else {
            const char32_t opener = before.at(cut - 1);
            opens = is_bracket_opener(opener);
            closes = opens && after < line.size() && line.at(after) == closer_of(opener);
        }
        const std::size_t inner = indent + (opens ? kIndent : 0);
        std::string text = "\n" + spaces(inner);
        if (closes) {
            text += "\n" + spaces(indent);
        }
        const Pos from{.line = at.line, .index = static_cast<int>(cut)};
        const Pos to{.line = at.line, .index = static_cast<int>(after)};
        const Coordinate a = coord(from);
        const Coordinate b = coord(to);
        const Pos end = edit(step, from, to, text);
        cursors.adjustForDelete(cursor, a, b);
        cursors.adjustForInsert(cursor, a, coord(end));
        cursor->update(coord({.line = at.line + 1, .index = static_cast<int>(inner)}), false);
    }
    end_step(step, merged, Group::kNone);
}

// Ctrl+Enter (a line below the cursor's) / Ctrl+Shift+Enter (above), at the line's indentation (one more below an
// opener).
void ScriptEditor::line_below(bool above)
{
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    const Pos at = main_cursor();
    const std::u32string line = line_text(at.line);
    const std::size_t indent = leading_blanks(line);
    if (above) {
        edit(step, {.line = at.line, .index = 0}, {.line = at.line, .index = 0}, spaces(indent) + "\n");
        set_cursor({.line = at.line, .index = static_cast<int>(indent)});
    } else {
        std::size_t last = line.size();
        while (last > 0 && is_blank(line.at(last - 1))) {
            --last;
        }
        const std::size_t extra = last > 0 && is_bracket_opener(line.at(last - 1)) ? kIndent : 0;
        const Pos end_of_line{.line = at.line, .index = static_cast<int>(line.size())};
        edit(step, end_of_line, end_of_line, "\n" + spaces(indent + extra));
        set_cursor({.line = at.line + 1, .index = static_cast<int>(indent + extra)});
    }
    end_step(step, merged, Group::kNone);
}

// Tab: spaces to the next tab stop (over a selection within a line: in its place); the lines indented when a
// selection spans lines or holds a whole line.
void ScriptEditor::insert_tab()
{
    const Cursor& main = cursors.getMain();
    const bool lines_selected = cursors.hasMultiple() ? cursors.anyHasSelection()
                                : main.hasSelection() && (main.getSelectionStart().line != main.getSelectionEnd().line ||
                                                          (pos(main.getSelectionStart()).index == 0 &&
                                                           pos(main.getSelectionEnd()).index == static_cast<int>(line_text(main.getSelectionEnd().line).size())));
    if (lines_selected) {
        shift_lines(false);
        return;
    }
    last_was_space_ = true;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    for (auto cursor = cursors.begin(); cursor < cursors.end(); ++cursor) {
        Coordinate start = cursor->getSelectionStart();
        if (cursor->hasSelection()) {
            const Coordinate end = cursor->getSelectionEnd();
            const Pos from = pos(start);
            edit(step, from, pos(end), "");
            start = coord(from);
            cursors.adjustForDelete(cursor, start, end);
        }
        const Pos at = pos(start);
        const int width = kIndent - (at.index % kIndent);
        const Pos end = edit(step, at, at, spaces(static_cast<std::size_t>(width)));
        cursors.adjustForInsert(cursor, start, coord(end));
        cursor->update(coord(end), false);
    }
    end_step(step, merged, Group::kNone);
}

std::vector<int> ScriptEditor::touched_lines() const
{
    std::set<int> lines;
    for (const Cursor& cursor : cursors) {
        const Coordinate start = cursor.getSelectionStart();
        Coordinate end = cursor.getSelectionEnd();
        int last = end.line;
        if (end.line > start.line && end.column == 0) {
            --last;
        }
        for (int line = start.line; line <= last; ++line) {
            lines.insert(line);
        }
    }
    return {lines.begin(), lines.end()};
}

void ScriptEditor::move_cursors(const std::function<int(int line, int index)>& moved)
{
    for (Cursor& cursor : cursors) {
        const Pos start = pos(cursor.getInteractiveStart());
        const Pos end = pos(cursor.getInteractiveEnd());
        cursor.update(coord({.line = start.line, .index = moved(start.line, start.index)}),
                      coord({.line = end.line, .index = moved(end.line, end.index)}));
    }
}

// Shift+Tab / Ctrl+[ (out) and Ctrl+] / Tab over lines (in): each line touched to the tab stop before / after its
// indentation; empty lines left as they are.
void ScriptEditor::shift_lines(bool out)
{
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    std::vector<std::pair<int, int>> deltas; // line -> its indentation's change
    for (const int line : touched_lines()) {
        const std::u32string text = line_text(line);
        const std::size_t have = leading_blanks(text);
        if (text.empty() || (out && have == 0)) {
            continue;
        }
        const std::size_t want = out ? ((have - 1) / kIndent) * kIndent : ((have / kIndent) + 1) * kIndent;
        edit(step, {.line = line, .index = 0}, {.line = line, .index = static_cast<int>(have)}, spaces(want));
        deltas.emplace_back(line, static_cast<int>(want) - static_cast<int>(have));
    }
    move_cursors([&](int line, int index) {
        for (const auto& [changed, delta] : deltas) {
            if (changed == line) {
                return index == 0 && delta > 0 ? 0 : std::max(0, index + delta);
            }
        }
        return index;
    });
    end_step(step, merged, Group::kNone);
}

// Ctrl+/: the lines touched commented at their least indentation (`// `), or - all of them commented - uncommented
// (`//` and one space after it); blank lines left alone.
void ScriptEditor::toggle_comments()
{
    last_was_space_ = false;
    const std::vector<int> lines = touched_lines();
    std::vector<int> filled;
    for (const int line : lines) {
        if (!all_blank(line_text(line))) {
            filled.push_back(line);
        }
    }
    if (filled.empty()) {
        return;
    }
    bool all_commented = true;
    std::size_t least = SIZE_MAX;
    for (const int line : filled) {
        const std::u32string text = line_text(line);
        const std::size_t lead = leading_blanks(text);
        least = std::min(least, lead);
        all_commented = all_commented && std::u32string_view(text).substr(lead).starts_with(U"//");
    }
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    struct Change {
        int line;
        std::size_t at;
        int delta;
    };
    std::vector<Change> changes;
    for (const int line : filled) {
        const std::u32string text = line_text(line);
        if (all_commented) {
            const std::size_t lead = leading_blanks(text);
            const std::size_t width = text.size() > lead + 2 && text.at(lead + 2) == U' ' ? 3 : 2;
            edit(step, {.line = line, .index = static_cast<int>(lead)}, {.line = line, .index = static_cast<int>(lead + width)}, "");
            changes.push_back({.line = line, .at = lead, .delta = -static_cast<int>(width)});
        } else {
            edit(step, {.line = line, .index = static_cast<int>(least)}, {.line = line, .index = static_cast<int>(least)}, "// ");
            changes.push_back({.line = line, .at = least, .delta = 3});
        }
    }
    move_cursors([&](int line, int index) {
        for (const Change& change : changes) {
            if (change.line == line && index > static_cast<int>(change.at)) {
                return std::max(static_cast<int>(change.at), index + change.delta);
            }
        }
        return index;
    });
    end_step(step, merged, Group::kNone);
}

// Backspace: an auto-closed pair the cursor is in the middle of, empty, goes whole; in a line's indentation back to
// the tab stop before; else the character before (or the line break).
void ScriptEditor::backspace()
{
    last_was_space_ = false;
    bool merged = false;
    Cursor& main = cursors.getMain();
    if (main.hasSelection()) {
        const Step step = begin_step(Group::kNone, &merged);
        const Pos from = edit(step, pos(main.getSelectionStart()), pos(main.getSelectionEnd()), "");
        set_cursor(from);
        end_step(step, merged, Group::kNone);
        return;
    }
    const Pos at = main_cursor();
    if (at.index == 0 && at.line == 0) {
        return;
    }
    const Step step = begin_step(Group::kDeleting, &merged);
    const std::u32string line = line_text(at.line);
    const auto index = static_cast<std::size_t>(at.index);
    Pos from{.line = at.line, .index = at.index - 1};
    Pos to = at;
    const bool in_pair = std::ranges::any_of(pairs_, [&](const Pair& pair) { return pair.open == from && pair.close == at; });
    if (in_pair) {
        to.index = at.index + 1;
    } else if (index == 0) {
        from = {.line = at.line - 1, .index = static_cast<int>(line_text(at.line - 1).size())};
    } else if (all_blank(std::u32string_view(line).substr(0, index))) {
        const std::size_t back = index % kIndent == 0 ? kIndent : index % kIndent;
        from.index = static_cast<int>(index - std::min(back, index));
    }
    edit(step, from, to, "");
    set_cursor(from);
    end_step(step, merged, Group::kDeleting);
}

// Home: the line's first non-space, or (there already, or the line blank) its start; Shift: selecting.
void ScriptEditor::smart_home(bool select)
{
    const Pos at = main_cursor();
    const std::u32string line = line_text(at.line);
    const auto first = static_cast<int>(leading_blanks(line));
    const Pos target{.line = at.line, .index = at.index == first ? 0 : first};
    cursors.clearAdditional();
    cursors.updateCurrentCursor(coord(target), select);
    makeCursorVisible();
}

// Ctrl+V: the clipboard's text in place of the selection, its line ends \n. A block pasted where the cursor stands in
// its line's indentation is moved to it: the first line's own indentation dropped (the cursor's is there), the others
// at the cursor's plus what each had past the block's least (the lines after the first, when the first was copied from
// its first non-space) - after VS Code's indentation on paste.
void ScriptEditor::paste_text()
{
    const char* clip = ImGui::GetClipboardText();
    if (clip == nullptr || clip[0] == '\0') {
        return;
    }
    std::string text = clip;
    std::erase(text, '\r');
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    Pos at = main_cursor();
    if (cursors.getMain().hasSelection()) {
        at = edit(step, pos(cursors.getMain().getSelectionStart()), pos(cursors.getMain().getSelectionEnd()), "");
    }
    const std::u32string line = line_text(at.line);
    if (text.find('\n') != std::string::npos && all_blank(std::u32string_view(line).substr(0, static_cast<std::size_t>(at.index)))) {
        std::vector<std::u32string> lines;
        const std::u32string wide = st::to_u32(text);
        std::size_t from = 0;
        while (true) {
            const std::size_t end = wide.find(U'\n', from);
            lines.push_back(wide.substr(from, end == std::u32string::npos ? std::u32string::npos : end - from));
            if (end == std::u32string::npos) {
                break;
            }
            from = end + 1;
        }
        auto least_of = [&](std::size_t first) {
            std::size_t least = SIZE_MAX;
            for (std::size_t k = first; k < lines.size(); ++k) {
                if (!all_blank(core::at(lines, k))) {
                    least = std::min(least, leading_blanks(core::at(lines, k)));
                }
            }
            return least;
        };
        const std::size_t first_lead = leading_blanks(lines.front());
        std::size_t least = first_lead > 0 ? std::min(first_lead, least_of(1)) : least_of(1);
        if (least == SIZE_MAX) {
            least = first_lead;
        }
        std::u32string out = lines.front().substr(first_lead);
        for (std::size_t k = 1; k < lines.size(); ++k) {
            const std::u32string& piece = core::at(lines, k);
            out += U'\n';
            if (all_blank(piece)) {
                continue;
            }
            const std::size_t lead = leading_blanks(piece);
            out += st::to_u32(spaces(static_cast<std::size_t>(at.index) + (lead > least ? lead - least : 0)));
            out += piece.substr(lead);
        }
        text = utf8(out);
    }
    set_cursor(edit(step, at, at, text));
    end_step(step, merged, Group::kNone);
}

// Redo a step in the order it was made (the widget's redo replays a step's changes backwards).
void ScriptEditor::redo_in_order()
{
    if (!transactions.canRedo()) {
        return;
    }
    Transaction& step = *core::at(transactions, transactions.getUndoIndex());
    std::ranges::reverse(step);
    transactions.redo(document, cursors);
    std::ranges::reverse(step);
    makeCursorVisible();
}

// --- completion -------------------------------------------------------------------------------------------------------

void close_list(Completion* completion)
{
    completion->list_hovered = false;
    completion->listing = false;
    completion->forced = false;
    completion->items.clear();
}

namespace {

// The list made again for what is typed at the cursor now (closed when nothing completes it): opened by typing a
// word (`typed_now`) or Ctrl+Space (`forced`), kept while the cursor stays in the same word.
void refresh_list(ScriptEditor* editor, Completion* c, bool forced, bool typed_now)
{
    int line = 0;
    int index = 0;
    editor->cursor(&line, &index);
    const st::Typed typed = st::typed_at(editor->GetLineText(line), index);
    const bool still = c->listing && line == c->typed_line && typed.start == c->typed.start;
    const bool keep_empty = forced || typed.where == st::Where::kNode || (still && c->forced);
    if (typed.where == st::Where::kNone || (!still && !forced && !typed_now) || (typed.prefix.empty() && !keep_empty) || !c->sources) {
        close_list(c);
        return;
    }
    c->items = st::complete(typed, c->sources(typed, !still), kMostItems);
    if (c->items.empty()) {
        close_list(c);
        return;
    }
    if (!still) {
        c->chosen = 0;
    }
    c->chosen = std::clamp(c->chosen, 0, static_cast<int>(c->items.size()) - 1);
    c->listing = true;
    c->forced = forced || (still && c->forced);
    c->typed = typed;
    c->typed_line = line;
}

// Before the widget sees the frame's keys: the list's own (Up / Down / Enter / Tab / Escape) taken from it. Enter or
// Tab with the word already as the chosen item spelled it: the list closes and the key does what it does (a new line)
// - VS Code's would take that Enter too.
bool list_keys(Completion* c, bool focused, const std::string& word)
{
    if (!c->listing || !focused || c->items.empty()) {
        return false;
    }
    const auto count = static_cast<int>(c->items.size());
    bool accept_now = false;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        c->chosen = (c->chosen + 1) % count;
        c->scroll_to_chosen = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
        c->chosen = (c->chosen + count - 1) % count;
        c->scroll_to_chosen = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
               ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
        if (core::at(c->items, static_cast<std::size_t>(std::clamp(c->chosen, 0, count - 1))).label == word) {
            close_list(c);
            return false;
        }
        accept_now = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        close_list(c);
    }
    const ImGuiID owner = ImGui::GetID("##scriptcomplete");
    for (const ImGuiKey key : {ImGuiKey_DownArrow, ImGuiKey_UpArrow, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Tab, ImGuiKey_Escape}) {
        ImGui::SetKeyOwner(key, owner, ImGuiInputFlags_LockThisFrame);
    }
    return accept_now;
}

} // namespace

void accept(ScriptEditor* editor, Completion* completion, const st::Item& item)
{
    int line = 0;
    int index = 0;
    editor->cursor(&line, &index);
    editor->replace(line, completion->typed.start, line, index, item.label);
    if (item.needs_binding) {
        st::Edit edit;
        if (st::add_binding(editor->GetText(), item.label, &edit)) {
            editor->replace(edit.line, edit.column, edit.end_line, edit.end_column, edit.text);
        }
    }
    close_list(completion);
    editor->SetFocus();
}

void frame(ScriptEditor* editor, Completion* completion, const char* id, bool* focused, bool* text_focused)
{
    // The frame's typing, before the widget takes it: Ctrl+Space (the list, the space not typed), whether a word goes on.
    ImGuiIO& io = ImGui::GetIO();
    bool typed_word = false;
    bool typed_other = false;
    bool ctrl_space = false;
    if (*text_focused) {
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
    }
    int line = 0;
    int index = 0;
    editor->cursor(&line, &index);
    const std::string word = completion->listing && completion->typed_line == line ? st::typed_at(editor->GetLineText(line), index).prefix : std::string();
    if (list_keys(completion, *text_focused, word) && !completion->items.empty()) {
        const st::Item chosen = core::at(completion->items, static_cast<std::size_t>(std::clamp(completion->chosen, 0, static_cast<int>(completion->items.size()) - 1)));
        accept(editor, completion, chosen);
    }
    editor->type(*text_focused);
    editor->Render(id, ImVec2(0.0F, 0.0F), false);
    *text_focused = ScriptEditor::text_has_focus(id);
    *focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (ctrl_space || (typed_word && !typed_other) || (completion->listing && !typed_other)) {
        refresh_list(editor, completion, ctrl_space, typed_word);
    } else if (typed_other) {
        close_list(completion);
    }
    if (!*focused && !completion->list_hovered) {
        close_list(completion); // (the focus gone elsewhere)
    }
}

} // namespace frontend::level_editor::script_editor
