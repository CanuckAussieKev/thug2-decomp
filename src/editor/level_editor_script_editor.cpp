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
// (round QEDIT) a quote of the language: Q's strings are "..." alone (' and ` are a name's characters there)
bool is_quote_in(char32_t c, st::Lang lang) { return lang == st::Lang::kQ ? c == U'"' : is_quote(c); }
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

// A line's indentation as it is written (its leading white space), one level more and one level less: a level is a
// tab where the indentation has one (a file brought in from elsewhere), else kIndent spaces.
std::u32string lead_of(std::u32string_view line) { return std::u32string(line.substr(0, leading_blanks(line))); }
std::u32string deeper(std::u32string lead)
{
    return lead.find(U'\t') != std::u32string::npos ? lead + U'\t' : lead + std::u32string(kIndent, U' ');
}
std::u32string shallower(std::u32string lead)
{
    if (!lead.empty() && lead.back() == U'\t') {
        lead.pop_back();
        return lead;
    }
    for (int k = 0; k < kIndent && !lead.empty() && lead.back() == U' '; ++k) {
        lead.pop_back();
    }
    return lead;
}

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
    column_at_ = {.line = -1, .index = -1};
    occurrence_word_.clear();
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

std::string ScriptEditor::selected_text() const
{
    for (const Cursor& cursor : cursors) {
        if (cursor.isMain()) {
            return document.getSectionText(cursor.getSelectionStart(), cursor.getSelectionEnd());
        }
    }
    return {};
}

void ScriptEditor::replace(int line, int index, int end_line, int end_index, std::string_view text, bool same_step)
{
    const Coordinate start = document.normalizeCoordinate(Coordinate(line, column_of(line, index)));
    const Coordinate end = document.normalizeCoordinate(Coordinate(end_line, column_of(end_line, end_index)));
    const Coordinate was = cursors.getMain().getInteractiveEnd();
    const int first = firstVisibleLine;
    const Pos pair_from = pos(start);
    const Pos pair_to = pos(end);
    const bool joined = same_step && transactions.getUndoIndex() > 0 && !transactions.canRedo();
    auto transaction = joined ? core::at(transactions, transactions.getUndoIndex() - 1) : startTransaction();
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
    if (joined) {
        cursors.update();
        transaction->setAfterState(cursors);
    } else {
        endTransaction(transaction);
    }
    // (the typing's pairs go on from here: a completion accepted inside brackets leaves their closers typed over)
    move_pairs(pair_from, pair_to, pos(new_end));
    group_ = Group::kNone;
    left_version_ = version();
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
              !transactions.canRedo() && transactions.getUndoIndex() > 0;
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

// A change at every cursor, the last in the text first (so a change never moves one still to be made): `make` is
// given the cursor's selection [from, to) - `change` starts as that range replaced by nothing - and says whether
// anything changes there. Each cursor ends bare at its change's end (or `at`), those after it moved with the text.
// (The widget's own way - Cursors::adjustForInsert - moves a later cursor's column for a change on another line.)
void ScriptEditor::edit_cursors(const Step& step, const std::function<bool(Pos from, Pos to, CursorEdit* change)>& make)
{
    cursors.update(); // (in the text's order, those overlapping made one)
    struct Held {
        Pos start, end; // the cursor's ends as the text stands now
    };
    std::vector<Held> held;
    for (const Cursor& cursor : cursors) {
        held.push_back({.start = pos(cursor.getInteractiveStart()), .end = pos(cursor.getInteractiveEnd())});
    }
    for (std::size_t k = held.size(); k-- > 0;) {
        Held& own = core::at(held, k);
        CursorEdit change{.from = std::min(own.start, own.end), .to = std::max(own.start, own.end)};
        if (!make(change.from, change.to, &change)) {
            continue;
        }
        const Pos end = edit(step, change.from, change.to, change.text);
        own.start = own.end = change.at_end ? end : change.at;
        auto moved = [&](Pos p) {
            return p.line == change.to.line ? Pos{.line = end.line, .index = end.index + (p.index - change.to.index)}
                                            : Pos{.line = p.line + (end.line - change.to.line), .index = p.index};
        };
        for (std::size_t later = k + 1; later < held.size(); ++later) {
            core::at(held, later) = {.start = moved(core::at(held, later).start), .end = moved(core::at(held, later).end)};
        }
    }
    for (std::size_t k = 0; k < held.size(); ++k) {
        core::at(cursors, k).update(coord(core::at(held, k).start), coord(core::at(held, k).end));
    }
    makeCursorVisible();
}

// A character typed at several cursors: in place of each one's selection (no closing pairs here).
void ScriptEditor::type_char_all(char32_t c)
{
    const bool space = is_blank(c);
    const bool new_word = !space && last_was_space_;
    bool merged = false;
    const Step step = begin_step(new_word || cursors.anyHasSelection() ? Group::kNone : Group::kTyping, &merged);
    last_was_space_ = space;
    edit_cursors(step, [&](Pos /*from*/, Pos /*to*/, CursorEdit* change) {
        change->text = utf8(std::u32string(1, c));
        return true;
    });
    end_step(step, merged, Group::kTyping);
}

// Backspace / Delete at several cursors: each one's selection, or the character before / after it.
void ScriptEditor::delete_all(bool on)
{
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    edit_cursors(step, [&](Pos from, Pos to, CursorEdit* change) {
        if (from == to && on) {
            const auto size = static_cast<int>(line_text(to.line).size());
            if (to.index < size) {
                ++change->to.index;
            } else if (to.line + 1 < document.lineCount()) {
                change->to = {.line = to.line + 1, .index = 0};
            }
        } else if (from == to && from.index > 0) {
            --change->from.index;
        } else if (from == to && from.line > 0) {
            change->from = {.line = from.line - 1, .index = static_cast<int>(line_text(from.line - 1).size())};
        }
        return change->from != change->to;
    });
    end_step(step, merged, Group::kNone);
}

// Ctrl+V at several cursors: the clipboard's text at each - a line each when it has as many lines as there are
// cursors (VS Code's rule).
void ScriptEditor::paste_all()
{
    const char* clip = ImGui::GetClipboardText();
    if (clip == nullptr || clip[0] == '\0') {
        return;
    }
    std::string text = clip;
    std::erase(text, '\r');
    std::vector<std::string> lines;
    std::size_t from = 0;
    const std::string_view whole = text.ends_with('\n') ? std::string_view(text).substr(0, text.size() - 1) : std::string_view(text);
    while (true) {
        const std::size_t end = whole.find('\n', from);
        lines.emplace_back(whole.substr(from, end == std::string_view::npos ? std::string_view::npos : end - from));
        if (end == std::string_view::npos) {
            break;
        }
        from = end + 1;
    }
    cursors.update();
    const bool each = lines.size() == cursors.size();
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    std::size_t k = cursors.size();
    edit_cursors(step, [&](Pos /*from*/, Pos /*to*/, CursorEdit* change) {
        --k; // (the last cursor first)
        change->text = each ? core::at(lines, k) : text;
        return true;
    });
    end_step(step, merged, Group::kNone);
}

// --- the frame's typing -----------------------------------------------------------------------------------------------

void ScriptEditor::type(bool text_focused)
{
    // (a change the typing didn't make - or a second cursor - and it no longer knows where its pairs are)
    if (version() != left_version_) {
        pairs_.clear();
        group_ = Group::kNone;
        left_version_ = version();
    }
    if (cursors.hasMultiple()) {
        pairs_.clear();
    }
    // (the column Up / Down keep lasts while the cursor stays where they left it)
    if (main_cursor() != column_at_) {
        column_at_ = {.line = -1, .index = -1};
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
    // One of two keys taken (`second`: which) - the arrows' and the pages' pairs.
    bool second = false;
    auto take_either = [&](ImGuiKey one, ImGuiKey other) {
        const bool first = take(one);
        second = !first && take(other);
        return first || second;
    };
    const bool selecting = cursors.getMain().hasSelection();
    // (a selection copied or cut - the widget's - is no whole line's copy)
    if ((selecting || !single) && ((ctrl && !alt && !shift && (ImGui::IsKeyPressed(ImGuiKey_C, false) || ImGui::IsKeyPressed(ImGuiKey_X, false) ||
                                                              ImGui::IsKeyPressed(ImGuiKey_Insert, false))) ||
                                   (shift && !ctrl && !alt && ImGui::IsKeyPressed(ImGuiKey_Delete, false)))) {
        line_clip_.clear();
    }
    if (ctrl && !alt && take_either(ImGuiKey_LeftArrow, ImGuiKey_RightArrow)) {
        move_word(second, shift);
    } else if (single && selecting && !ctrl && !alt && !shift && take_either(ImGuiKey_LeftArrow, ImGuiKey_RightArrow)) {
        // Left / Right with a selection: its start / end
        const Cursor& main = cursors.getMain();
        cursors.setCursor(second ? main.getSelectionEnd() : main.getSelectionStart());
        makeCursorVisible();
    } else if (single && !ctrl && !alt && take_either(ImGuiKey_UpArrow, ImGuiKey_DownArrow)) {
        move_vertical(second ? 1 : -1, false, shift);
    } else if (single && !ctrl && !alt && take_either(ImGuiKey_PageUp, ImGuiKey_PageDown)) {
        const int page = std::max(1, visibleLines - 2);
        move_vertical(second ? page : -page, true, shift);
    } else if (single && alt && !ctrl && take_either(ImGuiKey_UpArrow, ImGuiKey_DownArrow)) {
        if (shift) {
            copy_lines(second);
        } else {
            move_lines(second);
        }
    } else if (ctrl && !alt && take_either(ImGuiKey_UpArrow, ImGuiKey_DownArrow)) {
        // Ctrl+Up / Down: the view a line up / down (with Shift: nothing - the widget's selected to the file's end)
        if (!shift) {
            ScrollToLine(std::max(0, firstVisibleLine + (second ? 1 : -1)), Scroll::alignTop);
        }
    } else if (single && ctrl && shift && !alt && take(ImGuiKey_K)) {
        delete_lines();
    } else if (single && ctrl && !shift && !alt && take(ImGuiKey_L)) {
        select_lines();
    } else if (ctrl && !shift && !alt && take(ImGuiKey_D)) {
        next_occurrence();
    } else if (ctrl && shift && !alt && take(ImGuiKey_L)) {
        all_occurrences();
    } else if (!ctrl && !shift && !alt && (!single || selecting) && take(ImGuiKey_Escape)) {
        // Escape: one cursor again (its selection kept), then no selection
        if (!single) {
            cursors.clearAdditional();
        } else {
            cursors.setCursor(cursors.getMain().getInteractiveEnd());
        }
    } else if (single && !selecting && ((ctrl && !shift && !alt && (take(ImGuiKey_C) || take(ImGuiKey_Insert))))) {
        copy_line(false);
    } else if (single && !selecting && ((ctrl && !shift && !alt && take(ImGuiKey_X)) || (shift && !ctrl && !alt && take(ImGuiKey_Delete)))) {
        copy_line(true);
    } else if (!ctrl && !alt && (take(ImGuiKey_Enter) || take(ImGuiKey_KeypadEnter))) {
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
    } else if ((ctrl != alt) && !shift && take(ImGuiKey_Backspace)) {
        delete_word(false); // (Alt too: the widget's own word delete reads past the line at column 1)
    } else if ((ctrl != alt) && !shift && take(ImGuiKey_Delete)) {
        delete_word(true);
    } else if (!ctrl && !alt && take(ImGuiKey_Backspace)) {
        if (single) {
            backspace();
        } else {
            delete_all(false);
        }
    } else if (!ctrl && !alt && !shift && take(ImGuiKey_Delete)) {
        if (single) {
            delete_on();
        } else {
            delete_all(true);
        }
    } else if (single && !ctrl && !alt && take(ImGuiKey_Home)) {
        smart_home(shift);
    } else if ((ctrl && !shift && !alt && take(ImGuiKey_V)) || (shift && !ctrl && !alt && take(ImGuiKey_Insert))) {
        if (single) {
            paste_text();
        } else {
            paste_all();
        }
    }
    // The characters - none while Ctrl is held without Alt: those are a shortcut's (a posted Ctrl+S queues its 's' as
    // well as the key; Dear ImGui's InputText and VS Code drop it too), while Ctrl+Alt is AltGr and types (@ on a German
    // keyboard).
    if (!st::takes_characters(ctrl, alt)) {
        io.InputQueueCharacters.resize(0);
    }
    if (!io.InputQueueCharacters.empty()) {
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
            const auto c = static_cast<char32_t>(io.InputQueueCharacters[i]);
            if (c >= U' ' && c != 0x7F) {
                if (cursors.hasMultiple()) {
                    type_char_all(c);
                } else {
                    type_char(c);
                }
            }
        }
        io.InputQueueCharacters.resize(0);
    }
    left_version_ = version();
}

void ScriptEditor::type_char(char32_t c)
{
    const bool had_selection = cursors.getMain().hasSelection();
    if (had_selection && closer_of(c) != 0 && !is_bracket_closer(c) && (is_bracket_opener(c) || is_quote_in(c, lang_))) {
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
    } else if (!IsOverwriteEnabled() && is_quote_in(c, lang_) && closes_before(next) && !st::is_word_char(before) && !escaped(line, index)) {
        const st::Inside inside = st::inside_at(GetText(), at.line, at.index, lang_);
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
        const int opener = st::opener_line(GetText(), at.line, at.index, lang_);
        const std::u32string have(std::u32string_view(line).substr(0, index));
        const std::u32string want = opener >= 0 ? lead_of(line_text(opener)) : shallower(have);
        if (want != have) {
            edit(step, {.line = at.line, .index = 0}, {.line = at.line, .index = static_cast<int>(index)}, utf8(want));
            end = {.line = at.line, .index = static_cast<int>(want.size()) + 1};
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
    if (is_quote_in(c, lang_) && escaped(line, index)) {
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
    edit_cursors(step, [&](Pos from, Pos to, CursorEdit* change) {
        // (a selection goes: the line is what stands before it and what stands after it)
        const std::u32string line = line_text(from.line);
        const std::u32string last = from.line == to.line ? line : line_text(to.line);
        const std::u32string_view before = std::u32string_view(line).substr(0, static_cast<std::size_t>(from.index));
        const std::u32string_view rest = std::u32string_view(last).substr(static_cast<std::size_t>(to.index));
        const std::size_t after = leading_blanks(rest); // (the white space after the cursor goes)
        std::u32string indent = lead_of(line);
        std::size_t cut = before.size(); // (and the white space before it, but for a line's indentation)
        while (cut > 0 && is_blank(before.at(cut - 1))) {
            --cut;
        }
        bool opens = false;
        bool closes = false;
        if (cut == 0) {
            // In the line's indentation: the line left behind is empty, the new one has the indentation (the cursor's
            // column on a line of only white space).
            indent = after == rest.size() ? std::u32string(before) : indent;
        } else {
            const char32_t opener = before.at(cut - 1);
            closes = is_bracket_opener(opener) && after < rest.size() && rest.at(after) == closer_of(opener);
            const st::LineBrackets brackets = st::line_brackets(line, cut);
            opens = closes || brackets.open > 0;
            if (!opens && brackets.closer >= 0) {
                // the line ends what a line above began: the new line at that line's indentation
                const int began = st::opener_line(GetText(), from.line, brackets.closer, lang_);
                if (began >= 0) {
                    indent = lead_of(line_text(began));
                }
            }
        }
        std::u32string inner = opens ? deeper(indent) : indent;
        if (closes) {
            change->text = "\n" + utf8(inner) + "\n" + utf8(indent);
        } else {
            // (a closer after the cursor goes down a level back)
            if (cut != 0 && after < rest.size() && is_bracket_closer(rest.at(after))) {
                inner = shallower(inner);
            }
            change->text = "\n" + utf8(inner);
        }
        change->from = {.line = from.line, .index = static_cast<int>(cut)};
        change->to = {.line = to.line, .index = to.index + static_cast<int>(after)};
        change->at = {.line = from.line + 1, .index = static_cast<int>(inner.size())};
        change->at_end = false;
        return true;
    });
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
    const std::u32string indent = lead_of(line);
    if (above) {
        edit(step, {.line = at.line, .index = 0}, {.line = at.line, .index = 0}, utf8(indent) + "\n");
        set_cursor({.line = at.line, .index = static_cast<int>(indent.size())});
    } else {
        std::size_t last = line.size();
        while (last > 0 && is_blank(line.at(last - 1))) {
            --last;
        }
        const std::u32string inner = st::line_brackets(line, last).open > 0 ? deeper(indent) : indent;
        const Pos end_of_line{.line = at.line, .index = static_cast<int>(line.size())};
        edit(step, end_of_line, end_of_line, "\n" + utf8(inner));
        set_cursor({.line = at.line + 1, .index = static_cast<int>(inner.size())});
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
    edit_cursors(step, [&](Pos from, Pos /*to*/, CursorEdit* change) {
        change->text = spaces(static_cast<std::size_t>(kIndent - (from.index % kIndent)));
        return true;
    });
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
        filled = lines; // (only blank lines: the comment goes on them - VS Code's rule)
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
    // (a bare cursor standing where the comment went in goes after it)
    const bool bare = !cursors.anyHasSelection();
    move_cursors([&](int line, int index) {
        for (const Change& change : changes) {
            if (change.line == line && (index > static_cast<int>(change.at) || (bare && change.delta > 0 && index == static_cast<int>(change.at)))) {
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

// Delete: the selection, or the character after the cursor (the line break at a line's end); pressed again and again
// one undo step.
void ScriptEditor::delete_on()
{
    last_was_space_ = false;
    bool merged = false;
    Cursor& main = cursors.getMain();
    if (main.hasSelection()) {
        const Step step = begin_step(Group::kNone, &merged);
        set_cursor(edit(step, pos(main.getSelectionStart()), pos(main.getSelectionEnd()), ""));
        end_step(step, merged, Group::kNone);
        return;
    }
    const Pos at = main_cursor();
    const auto size = static_cast<int>(line_text(at.line).size());
    if (at.index >= size && at.line + 1 >= document.lineCount()) {
        return;
    }
    const Step step = begin_step(Group::kDeletingOn, &merged);
    edit(step, at, at.index < size ? Pos{.line = at.line, .index = at.index + 1} : Pos{.line = at.line + 1, .index = 0}, "");
    set_cursor(at);
    end_step(step, merged, Group::kDeletingOn);
}

// Ctrl+Backspace / Ctrl+Delete at every cursor: the selection, or the word before / after (script_text's rule); at a
// line's start the line break alone, at its end the break and the next line's indentation.
void ScriptEditor::delete_word(bool right)
{
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    edit_cursors(step, [&](Pos from, Pos to, CursorEdit* change) {
        if (from == to) {
            const std::u32string line = line_text(from.line);
            const auto index = static_cast<std::size_t>(from.index);
            if (right && index < line.size()) {
                change->to.index = static_cast<int>(st::delete_word_right(line, index));
            } else if (right && from.line + 1 < document.lineCount()) {
                change->to = {.line = from.line + 1, .index = static_cast<int>(leading_blanks(line_text(from.line + 1)))};
            } else if (!right && index > 0) {
                change->from.index = static_cast<int>(st::delete_word_left(line, index));
            } else if (!right && from.line > 0) {
                change->from = {.line = from.line - 1, .index = static_cast<int>(line_text(from.line - 1).size())};
            }
        }
        return change->from != change->to;
    });
    end_step(step, merged, Group::kNone);
}

// Ctrl+Left / Ctrl+Right at every cursor (Shift: selecting): the start of the word before / the end of the word
// after; from a line's start / end on into the line above / below.
void ScriptEditor::move_word(bool right, bool select)
{
    group_ = Group::kNone;
    for (Cursor& cursor : cursors) {
        Pos at = pos(cursor.getInteractiveEnd());
        std::u32string line = line_text(at.line);
        if (right && at.index >= static_cast<int>(line.size()) && at.line + 1 < document.lineCount()) {
            at = {.line = at.line + 1, .index = 0};
            line = line_text(at.line);
        } else if (!right && at.index == 0 && at.line > 0) {
            line = line_text(at.line - 1);
            at = {.line = at.line - 1, .index = static_cast<int>(line.size())};
        }
        const auto index = static_cast<std::size_t>(at.index);
        at.index = static_cast<int>(right ? st::word_right(line, index) : st::word_left(line, index));
        cursor.update(coord(at), select);
    }
    makeCursorVisible();
}

// Up / Down / PageUp / PageDown (Shift: selecting): the column the cursor had when these began is kept through
// shorter lines; Up on the first line goes to its start, Down on the last to its end.
void ScriptEditor::move_vertical(int lines, bool page, bool select)
{
    group_ = Group::kNone;
    const Pos at = main_cursor();
    if (at != column_at_) {
        column_ = at.index;
    }
    const int last = document.lineCount() - 1;
    Pos to{.line = std::clamp(at.line + lines, 0, last), .index = 0};
    const auto size = static_cast<int>(line_text(to.line).size());
    to.index = std::min(column_, size);
    if (!page && at.line + lines < 0) {
        to.index = 0;
    } else if (!page && at.line + lines > last) {
        to.index = size;
    }
    cursors.updateCurrentCursor(coord(to), select);
    makeCursorVisible();
    column_at_ = to;
}

// Alt+Up / Alt+Down: the cursor's line - or the lines its selection touches - changes places with the line above /
// below; the cursor and the selection go with it.
void ScriptEditor::move_lines(bool down)
{
    const std::vector<int> lines = touched_lines();
    const int first = lines.front();
    const int last = lines.back();
    if (down ? last + 1 >= document.lineCount() : first == 0) {
        return;
    }
    last_was_space_ = false;
    Cursor& main = cursors.getMain();
    const Pos start = pos(main.getInteractiveStart());
    const Pos end = pos(main.getInteractiveEnd());
    std::string block;
    for (int line = first; line <= last; ++line) {
        block += (line == first ? "" : "\n") + utf8(line_text(line));
    }
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    if (down) {
        const std::u32string other = line_text(last + 1);
        edit(step, {.line = first, .index = 0}, {.line = last + 1, .index = static_cast<int>(other.size())}, utf8(other) + "\n" + block);
    } else {
        const std::u32string other = line_text(first - 1);
        edit(step, {.line = first - 1, .index = 0}, {.line = last, .index = static_cast<int>(line_text(last).size())}, block + "\n" + utf8(other));
    }
    const int by = down ? 1 : -1;
    main.update(coord({.line = start.line + by, .index = start.index}), coord({.line = end.line + by, .index = end.index}));
    makeCursorVisible();
    end_step(step, merged, Group::kNone);
}

// Shift+Alt+Down / Shift+Alt+Up: the cursor's line - or the lines its selection touches - copied below; Down leaves
// the cursor (and the selection) on the copy, Up where it was.
void ScriptEditor::copy_lines(bool down)
{
    const std::vector<int> lines = touched_lines();
    const int first = lines.front();
    const int last = lines.back();
    last_was_space_ = false;
    Cursor& main = cursors.getMain();
    const Pos start = pos(main.getInteractiveStart());
    const Pos end = pos(main.getInteractiveEnd());
    std::string block;
    for (int line = first; line <= last; ++line) {
        block += "\n" + utf8(line_text(line));
    }
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    const Pos below{.line = last, .index = static_cast<int>(line_text(last).size())};
    edit(step, below, below, block);
    const int by = down ? last - first + 1 : 0;
    main.update(coord({.line = start.line + by, .index = start.index}), coord({.line = end.line + by, .index = end.index}));
    makeCursorVisible();
    end_step(step, merged, Group::kNone);
}

// Ctrl+Shift+K: the cursor's line - or the lines its selection touches - gone, with a line break (the one before
// them at the file's end); the cursor keeps its column on the line that takes their place.
void ScriptEditor::delete_lines()
{
    const std::vector<int> lines = touched_lines();
    const int first = lines.front();
    const int last = lines.back();
    const int index = main_cursor().index;
    last_was_space_ = false;
    bool merged = false;
    const Step step = begin_step(Group::kNone, &merged);
    int line = first;
    if (last + 1 < document.lineCount()) {
        edit(step, {.line = first, .index = 0}, {.line = last + 1, .index = 0}, "");
    } else if (first > 0) {
        line = first - 1;
        edit(step, {.line = line, .index = static_cast<int>(line_text(line).size())}, {.line = last, .index = static_cast<int>(line_text(last).size())}, "");
    } else {
        edit(step, {.line = 0, .index = 0}, {.line = last, .index = static_cast<int>(line_text(last).size())}, "");
    }
    set_cursor({.line = line, .index = std::min(index, static_cast<int>(line_text(line).size()))});
    makeCursorVisible();
    end_step(step, merged, Group::kNone);
}

// Ctrl+L: the lines the selection touches selected whole, with the last one's line break - again: the next line too.
void ScriptEditor::select_lines()
{
    group_ = Group::kNone;
    const Cursor& main = cursors.getMain();
    const int first = main.getSelectionStart().line;
    const int next = main.getSelectionEnd().line + 1;
    const int last = document.lineCount() - 1;
    const Pos end = next > last ? Pos{.line = last, .index = static_cast<int>(line_text(last).size())} : Pos{.line = next, .index = 0};
    set_selection({.line = first, .index = 0}, end);
    makeCursorVisible();
}

// Ctrl+D: from a bare cursor the word it is in (or touches) selected; with a selection its next occurrence selected
// by another cursor - whole words only when the selection is a word Ctrl+D selected (VS Code's rule), else the
// widget's (the text anywhere).
void ScriptEditor::next_occurrence()
{
    group_ = Group::kNone;
    if (!cursors.hasMultiple() && !cursors.getMain().hasSelection()) {
        const Pos at = main_cursor();
        const auto [from, to] = st::word_at(line_text(at.line), static_cast<std::size_t>(at.index));
        if (from < to) {
            set_selection({.line = at.line, .index = static_cast<int>(from)}, {.line = at.line, .index = static_cast<int>(to)});
            occurrence_word_ = selected_text();
        }
        return;
    }
    const Cursor& current = cursors.getCurrent();
    if (!current.hasSelection()) {
        return;
    }
    const std::string text = document.getSectionText(current.getSelectionStart(), current.getSelectionEnd());
    if (text != occurrence_word_) {
        occurrence_word_.clear();
        addNextOccurrence();
        return;
    }
    Coordinate from = current.getSelectionEnd();
    Coordinate first = Coordinate::invalid();
    Coordinate start;
    Coordinate end;
    while (document.findText(from, text, true, false, start, end) && start != first) {
        if (!first.isValid()) {
            first = start;
        }
        const Pos a = pos(start);
        const Pos b = pos(end);
        const auto word = st::word_at(line_text(a.line), static_cast<std::size_t>(a.index));
        if (a.line == b.line && word.first == static_cast<std::size_t>(a.index) && word.second == static_cast<std::size_t>(b.index)) {
            const bool have = std::ranges::any_of(cursors, [&](const Cursor& cursor) { return cursor.getSelectionStart() == start; });
            if (!have) {
                cursors.addCursor(start, end);
                makeCursorVisible();
            }
            return;
        }
        from = end;
    }
}

// Ctrl+Shift+L: every occurrence of the selection selected, each by a cursor (from a bare cursor: its word's, whole
// words only - Ctrl+D pressed until nothing more is found).
void ScriptEditor::all_occurrences()
{
    if (!cursors.hasMultiple() && !cursors.getMain().hasSelection()) {
        next_occurrence();
    }
    const Cursor& current = cursors.getCurrent();
    if (!current.hasSelection()) {
        return;
    }
    if (document.getSectionText(current.getSelectionStart(), current.getSelectionEnd()) != occurrence_word_) {
        selectAllOccurrences(); // (a selection made by hand: the widget's - the text anywhere)
        return;
    }
    std::size_t before = 0;
    while (cursors.size() != before) {
        before = cursors.size();
        next_occurrence();
    }
}

// Ctrl+C / Ctrl+X with no selection: the cursor's line with its line break on the clipboard (and remembered as such:
// Ctrl+V puts it above the cursor's line); cut: the line gone.
void ScriptEditor::copy_line(bool cut)
{
    line_clip_ = utf8(line_text(main_cursor().line)) + "\n";
    ImGui::SetClipboardText(line_clip_.c_str());
    if (cut) {
        delete_lines();
    }
}

// A double or a triple click on the text, before Render: ours - the word under the mouse by VS Code's rule (a name
// with its underscores; a run of separators or of blanks; past the line's end its last run), the whole line for a
// triple one - and the widget sees no click this frame (the button taken as the keys are; its own word stops at _
// and, past a line's end, reads beyond the line).
void ScriptEditor::take_clicks(const char* id)
{
    const ImGuiIO& io = ImGui::GetIO();
    const int clicks = io.MouseClickedCount[ImGuiMouseButton_Left];
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || (clicks != 2 && clicks != 3)) {
        return;
    }
    // the widget's window as it was drawn last frame
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImGuiID child_id = ImGui::GetID(id);
    const ImGuiWindow* child = g.HoveredWindow;
    if (child == nullptr || child->ChildId != child_id || child->ParentWindow != ImGui::GetCurrentWindow()) {
        return;
    }
    const float x = io.MousePos.x - child->DC.CursorStartPos.x; // (in the text's own space, scrolled with it)
    const float y = io.MousePos.y - child->DC.CursorStartPos.y;
    if (x - child->Scroll.x <= textOffset || glyphSize.x <= 0.0F || glyphSize.y <= 0.0F) {
        return; // (the line numbers: the widget's)
    }
    const int line = std::clamp(static_cast<int>(y / glyphSize.y), 0, document.lineCount() - 1);
    const std::u32string text = line_text(line);
    const int index = std::clamp(index_of(line, static_cast<int>((x - textOffset) / glyphSize.x)), 0, static_cast<int>(text.size()));
    group_ = Group::kNone;
    if (clicks == 3) {
        const bool last = line + 1 >= document.lineCount();
        set_selection({.line = line, .index = 0}, last ? Pos{.line = line, .index = static_cast<int>(text.size())} : Pos{.line = line + 1, .index = 0});
    } else {
        const auto [from, to] = st::run_at(text, static_cast<std::size_t>(index));
        set_selection({.line = line, .index = static_cast<int>(from)}, {.line = line, .index = static_cast<int>(to)});
        occurrence_word_.clear();
    }
    makeCursorVisible();
    ImGui::SetKeyOwner(ImGuiKey_MouseLeft, ImGui::GetID("##scriptclicks"), ImGuiInputFlags_LockThisFrame);
}

namespace {

// The widget's child window as it was drawn (in the current window).
const ImGuiWindow* text_window(const char* id)
{
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImGuiID child_id = ImGui::GetID(id);
    for (const ImGuiWindow* window : g.Windows) {
        if (window->ChildId == child_id && window->ParentWindow == ImGui::GetCurrentWindow()) {
            return window;
        }
    }
    return nullptr;
}

} // namespace

bool ScriptEditor::place_under_mouse(const char* id, Pos* at) const
{
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImGuiWindow* child = text_window(id);
    if (child == nullptr || g.HoveredWindow != child || glyphSize.x <= 0.0F || glyphSize.y <= 0.0F) {
        return false;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float x = mouse.x - child->DC.CursorStartPos.x;
    const float y = mouse.y - child->DC.CursorStartPos.y;
    if (x - child->Scroll.x <= textOffset || y < 0.0F) {
        return false;
    }
    const int line = static_cast<int>(y / glyphSize.y);
    if (line >= document.lineCount()) {
        return false;
    }
    const int index = index_of(line, static_cast<int>((x - textOffset) / glyphSize.x));
    if (index < 0 || index >= static_cast<int>(line_text(line).size())) {
        return false; // (past the line's end)
    }
    *at = {.line = line, .index = index};
    return true;
}

bool ScriptEditor::screen_of(const char* id, Pos at, ImVec2* screen) const
{
    const ImGuiWindow* child = text_window(id);
    if (child == nullptr) {
        return false;
    }
    const int line = std::clamp(at.line, 0, document.lineCount());
    const int column = line < document.lineCount() ? column_of(line, at.index) : 0;
    *screen = ImVec2(child->DC.CursorStartPos.x + textOffset + (static_cast<float>(column) * glyphSize.x),
                     child->DC.CursorStartPos.y + (static_cast<float>(line) * glyphSize.y));
    return true;
}

// Shift+F3: the match before the selection (the widget only looks forward: the matches are walked from the file's
// start, the last one before the selection taken - the file's last when there is none before).
void ScriptEditor::find_previous()
{
    if (findText.empty()) {
        return;
    }
    const Coordinate here = cursors.getCurrent().getSelectionStart();
    Coordinate from(0, 0);
    Coordinate start;
    Coordinate end;
    Coordinate first = Coordinate::invalid();
    Coordinate best_start = Coordinate::invalid();
    Coordinate best_end;
    Coordinate last_start = Coordinate::invalid();
    Coordinate last_end;
    while (document.findText(from, findText, caseSensitiveFind, wholeWordFind, start, end) && start != first && (!first.isValid() || start > first)) {
        if (!first.isValid()) {
            first = start;
        }
        if (start < here) {
            best_start = start;
            best_end = end;
        }
        last_start = start;
        last_end = end;
        from = end;
    }
    if (best_start.isValid()) {
        cursors.setCursor(best_start, best_end);
    } else if (last_start.isValid()) {
        cursors.setCursor(last_start, last_end);
    }
    makeCursorVisible();
    focusOnEditor = true;
}

// Ctrl+F / Ctrl+H: the find box, looking for the selected text (within a line) or the word at the cursor - the
// widget opens it for Ctrl+F itself; F3: the next match (looking for the selection when nothing is looked for yet);
// Escape: the box shut and the text focused again.
void ScriptEditor::find_keys(bool panel_focused, bool text_focused)
{
    if (!panel_focused) {
        return;
    }
    const bool ctrl = ImGui::IsKeyDown(ImGuiMod_Ctrl);
    const bool shift = ImGui::IsKeyDown(ImGuiMod_Shift);
    const bool alt = ImGui::IsKeyDown(ImGuiMod_Alt);
    auto wanted = [&] {
        std::string text = selected_text();
        if (text.empty() && !cursors.hasMultiple()) {
            const Pos at = main_cursor();
            const std::u32string line = line_text(at.line);
            const auto [from, to] = st::word_at(line, static_cast<std::size_t>(at.index));
            text = utf8(std::u32string_view(line).substr(from, to - from));
        }
        return text.find('\n') == std::string::npos ? text : std::string();
    };
    if (ctrl && !shift && !alt && (ImGui::IsKeyPressed(ImGuiKey_F, false) || ImGui::IsKeyPressed(ImGuiKey_H, false))) {
        if (const std::string text = wanted(); text_focused && !text.empty()) {
            findText = text;
        }
        OpenFindReplaceWindow();
    } else if (!ctrl && !alt && ImGui::IsKeyPressed(ImGuiKey_F3, true)) {
        if (findText.empty()) {
            findText = wanted();
        }
        if (shift) {
            find_previous();
        } else {
            findNext();
        }
    } else if (!ctrl && !shift && !alt && findReplaceVisible && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        findReplaceVisible = false;
        focusOnEditor = true;
        ImGui::SetKeyOwner(ImGuiKey_Escape, ImGui::GetID("##scriptfind"), ImGuiInputFlags_LockThisFrame);
    }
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
    } else if (text == line_clip_) {
        // a line copied with no selection: above the cursor's line, the cursor where it was in its own
        edit(step, {.line = at.line, .index = 0}, {.line = at.line, .index = 0}, text);
        set_cursor({.line = at.line + 1, .index = at.index});
        makeCursorVisible();
        end_step(step, merged, Group::kNone);
        return;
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
void refresh_list(ScriptEditor* editor, Completion* c, const Assist* assist, bool forced, bool typed_now)
{
    int line = 0;
    int index = 0;
    editor->cursor(&line, &index);
    const st::Lang lang = editor->lang();
    st::Typed typed = st::typed_at(editor->GetLineText(line), index, lang);
    // (round EDHINTS) a key typed in the { } given to a command's call: its fields, not the commands (round QEDIT: Q's
    // fields are the statement's `name=`)
    const script_assist::CommandFacts* fields_of = nullptr;
    if (assist != nullptr && assist->syntax != nullptr && assist->knowledge && typed.where == st::Where::kCommand) {
        const script_assist::CallSite site = assist->syntax->call_at(editor->GetText(), line, index);
        if (site.found && site.in_fields && site.at_key) {
            typed.where = st::Where::kField;
            fields_of = assist->knowledge().find(site.command);
        }
    }
    const bool still = c->listing && line == c->typed_line && typed.start == c->typed.start;
    const bool keep_empty = forced || typed.where == st::Where::kNode || (still && c->forced);
    if (typed.where == st::Where::kNone || (!still && !forced && !typed_now) || (typed.prefix.empty() && !keep_empty) || !c->sources) {
        close_list(c);
        return;
    }
    if (typed.where == st::Where::kField) {
        c->items.clear();
        if (fields_of != nullptr) {
            for (const script_assist::FieldItem& field : script_assist::complete_fields(*fields_of, typed.prefix, kMostItems)) {
                c->items.push_back({.label = field.name,
                                    .kind = st::ItemKind::kField,
                                    .hint = field.line,
                                    .needs_binding = false,
                                    .suffix = lang == st::Lang::kQ ? "=" : "",
                                    .detail = field.description});
            }
        }
    } else {
        c->items = st::complete(typed, c->sources(typed, !still), kMostItems);
    }
    // (nothing, or only the word as it stands - with nothing to bind: no list, the keys are the text's)
    if (c->items.empty() || (c->items.size() == 1 && c->items.front().label == typed.prefix && !c->items.front().needs_binding)) {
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
    // (a Q field's "=" only when the next character isn't one already)
    const std::u32string rest = st::to_u32(editor->GetLineText(line));
    const bool has_suffix = !item.suffix.empty() && static_cast<std::size_t>(index) < rest.size() && rest.at(static_cast<std::size_t>(index)) == U'=';
    editor->replace(line, completion->typed.start, line, index, item.label + (has_suffix ? std::string() : item.suffix));
    if (item.needs_binding) {
        st::Edit edit;
        if (st::add_binding(editor->GetText(), item.label, &edit)) {
            editor->replace(edit.line, edit.column, edit.end_line, edit.end_column, edit.text, true); // (one undo step)
        }
    }
    close_list(completion);
    editor->SetFocus();
}

void close_help(Assist* assist)
{
    assist->signature_open = false;
    assist->keyboard_hover = false;
    assist->chord = false;
    assist->mouse_at = {.line = -1, .index = -1};
}

bool save_key(bool focused)
{
    const ImGuiIO& io = ImGui::GetIO();
    return focused && io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_S, false);
}

namespace {

constexpr ImU32 kActivePiece = IM_COL32(79, 193, 255, 255); // (VS Code's: the parameter being typed)
constexpr float kHelpGap = 2.0F;

// The help window's flags: shown over the text, never taking the focus.
constexpr ImGuiWindowFlags kHelpFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs;

// (round EDOCS) the documentation's sentences wrap at this many font heights
constexpr float kHelpWrapEms = 38.0F;

// The first `bright` lines as text, the rest dimmer, each wrapped.
void draw_lines(const std::vector<std::string>& lines, std::size_t bright = 1)
{
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * kHelpWrapEms);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i < bright) {
            ImGui::TextUnformatted(lines.at(i).c_str());
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextUnformatted(lines.at(i).c_str());
            ImGui::PopStyleColor();
        }
    }
    ImGui::PopTextWrapPos();
}

// The frame's help after the text is drawn: the signature followed (or opened: `opened` - ( , { typed or
// Ctrl+Shift+Space), the hover under the mouse or at the cursor.
void help_frame(ScriptEditor* editor, Assist* a, const char* id, bool opened, bool hover_key, bool typed_any, bool focused)
{
    a->signature = {};
    a->hover.clear();
    if (a->syntax == nullptr || !a->knowledge || !focused) {
        a->signature_open = false;
        a->keyboard_hover = false;
        return;
    }
    const script_assist::Knowledge& knowledge = a->knowledge();
    const Pos at = editor->main_cursor();
    std::string text;
    auto whole = [&]() -> const std::string& {
        if (text.empty()) {
            text = editor->GetText();
        }
        return text;
    };
    // signature help
    if (opened || a->signature_open) {
        const script_assist::CallSite site = a->syntax->call_at(whole(), at.line, at.index);
        const script_assist::CommandFacts* command = site.found ? knowledge.find(site.command) : nullptr;
        a->signature_open = command != nullptr;
        if (command != nullptr) {
            a->call_line = site.open_line;
            a->call_column = site.open_column;
            a->signature = script_assist::signature(*command, site, a->syntax->language());
        }
    }
    ImVec2 cursor_screen;
    if (a->signature_open && editor->screen_of(id, at, &cursor_screen)) {
        ImGui::SetNextWindowPos(ImVec2(cursor_screen.x, cursor_screen.y - kHelpGap), ImGuiCond_Always, ImVec2(0.0F, 1.0F));
        if (ImGui::Begin("##scriptsignature", nullptr, kHelpFlags)) {
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
            bool first = true;
            for (const script_assist::Piece& piece : a->signature.pieces) {
                if (!first) {
                    ImGui::SameLine(0.0F, 0.0F);
                }
                first = false;
                if (piece.active) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kActivePiece));
                }
                ImGui::TextUnformatted(piece.text.c_str());
                if (piece.active) {
                    ImGui::PopStyleColor();
                }
            }
            if (!a->signature.detail.empty()) {
                ImGui::TextUnformatted(a->signature.detail.c_str());
            }
            if (!a->signature.doc.empty()) {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * kHelpWrapEms);
                ImGui::TextUnformatted(a->signature.doc.c_str()); // (round EDOCS)
                ImGui::PopTextWrapPos();
            }
            ImGui::TextDisabled("%s", a->signature.about.c_str());
        }
        ImGui::End();
    }
    // hover: Ctrl+K Ctrl+I at the cursor (until it moves or something is typed), else the mouse resting on a word
    if (hover_key) {
        a->keyboard_hover = true;
        a->keyboard_at = at;
    } else if (a->keyboard_hover && (at != a->keyboard_at || typed_any)) {
        a->keyboard_hover = false;
    }
    if (a->keyboard_hover) {
        std::size_t bright = 1;
        a->hover = script_assist::hover(a->syntax->word_at(whole(), at.line, at.index), knowledge, a->syntax->language(), &bright);
        if (!a->hover.empty() && editor->screen_of(id, {.line = at.line + 1, .index = at.index}, &cursor_screen)) {
            ImGui::SetNextWindowPos(cursor_screen);
            if (ImGui::Begin("##scripthover", nullptr, kHelpFlags)) {
                ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
                draw_lines(a->hover, bright);
            }
            ImGui::End();
        }
        return;
    }
    Pos mouse;
    if (!editor->place_under_mouse(id, &mouse) || ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        a->mouse_at = {.line = -1, .index = -1};
        return;
    }
    const script_assist::Word word = a->syntax->word_at(whole(), mouse.line, mouse.index);
    const Pos key{.line = mouse.line, .index = word.start};
    if (word.kind == script_assist::WordKind::kNone) {
        a->mouse_at = {.line = -1, .index = -1};
        return;
    }
    if (key != a->mouse_at) {
        a->mouse_at = key;
        a->mouse_since = ImGui::GetTime();
        return;
    }
    if (ImGui::GetTime() - a->mouse_since < kHoverDelay) {
        return;
    }
    std::size_t bright = 1;
    a->hover = script_assist::hover(word, knowledge, a->syntax->language(), &bright);
    if (!a->hover.empty()) {
        ImGui::BeginTooltip();
        draw_lines(a->hover, bright);
        ImGui::EndTooltip();
    }
}

} // namespace

void frame(ScriptEditor* editor, Completion* completion, Assist* assist, const char* id, bool* focused, bool* text_focused)
{
    // The frame's typing, before the widget takes it: Ctrl+Space (the list, the space not typed), whether a word goes on.
    ImGuiIO& io = ImGui::GetIO();
    bool typed_word = false;
    bool typed_other = false;
    bool ctrl_space = false;
    bool opened = false; // (round EDHINTS) the signature's: ( , { typed, or Ctrl+Shift+Space
    bool hover_key = false;
    const bool list_was_open = completion->listing;
    if (*text_focused) {
        const bool space = ImGui::IsKeyPressed(ImGuiKey_Space, false);
        ctrl_space = io.KeyCtrl && !io.KeyShift && space;
        opened = assist != nullptr && io.KeyCtrl && io.KeyShift && space;
        const int typed_count = st::takes_characters(io.KeyCtrl, io.KeyAlt) ? io.InputQueueCharacters.Size : 0;
        for (int i = 0; i < typed_count; ++i) {
            const auto c = static_cast<char32_t>(io.InputQueueCharacters[i]);
            if (st::is_word_char(c) || c == U'.') {
                typed_word = true;
            } else {
                typed_other = true;
            }
            // (Q's: a space or = after a command's words - its fields follow; round QEDIT)
            const bool q = editor->lang() == st::Lang::kQ;
            opened = opened || (assist != nullptr && (q ? (c == U' ' || c == U'=') : (c == U'(' || c == U',' || c == U'{')));
        }
        if (ctrl_space || (opened && io.KeyCtrl)) {
            io.InputQueueCharacters.resize(0); // (no space typed: Ctrl+Space is the list's, Ctrl+Shift+Space the signature's)
            typed_other = false;
        }
        if (assist != nullptr) {
            const ImGuiID owner = ImGui::GetID("##scripthelp");
            // Ctrl+K Ctrl+I: the hover at the cursor (Ctrl+K alone does nothing else here)
            if (assist->chord && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_I, false)) {
                hover_key = true;
                assist->chord = false;
                ImGui::SetKeyOwner(ImGuiKey_I, owner, ImGuiInputFlags_LockThisFrame);
            } else if (io.KeyCtrl && !io.KeyShift && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_K, false)) {
                assist->chord = true;
                ImGui::SetKeyOwner(ImGuiKey_K, owner, ImGuiInputFlags_LockThisFrame);
            } else if (typed_word || typed_other) {
                assist->chord = false;
            }
            // Escape closes the help first (the list's own Escape before it)
            if (!list_was_open && (assist->signature_open || assist->keyboard_hover || !assist->hover.empty()) &&
                ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                close_help(assist);
                assist->hover.clear();
                ImGui::SetKeyOwner(ImGuiKey_Escape, owner, ImGuiInputFlags_LockThisFrame);
            }
        }
    }
    int line = 0;
    int index = 0;
    editor->cursor(&line, &index);
    const std::string word = completion->listing && completion->typed_line == line ? st::typed_at(editor->GetLineText(line), index, editor->lang()).prefix : std::string();
    if (list_keys(completion, *text_focused, word) && !completion->items.empty()) {
        const st::Item chosen = core::at(completion->items, static_cast<std::size_t>(std::clamp(completion->chosen, 0, static_cast<int>(completion->items.size()) - 1)));
        accept(editor, completion, chosen);
    }
    editor->find_keys(*focused, *text_focused);
    editor->type(*text_focused);
    editor->take_clicks(id);
    editor->Render(id, ImVec2(0.0F, 0.0F), false);
    *text_focused = ScriptEditor::text_has_focus(id);
    *focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (ctrl_space || (typed_word && !typed_other) || (completion->listing && !typed_other)) {
        refresh_list(editor, completion, assist, ctrl_space, typed_word);
    } else if (typed_other) {
        close_list(completion);
    }
    if (!*focused && !completion->list_hovered) {
        close_list(completion); // (the focus gone elsewhere)
    }
    if (assist != nullptr) {
        help_frame(editor, assist, id, opened, hover_key, typed_word || typed_other, *focused);
    }
}

} // namespace frontend::level_editor::script_editor
