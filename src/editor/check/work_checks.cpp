// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the level editor's rules that keep the user's work
// (editor/level_editor_work_rules.h), offline:
//   - the undo history: its depth from [editor] undo_depth (default and limits); the saved point lost when a step at
//     or before it is dropped off the bottom - a history of more steps than its depth, saved with an empty history,
//     undone back to the bottom, is not "saved" (the saved point was the empty history, whose steps' changes are still
//     in the level); a step dropped above the saved point loses nothing;
//   - Undo History's names for a drag: Move, Rotate, Scale by the tool;
//   - the view's hidden state for the next session: written and read back, a later version's lines skipped, not a
//     view file refused.
// Run from editor_check.cpp's main (work_checks()).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "editor/level_editor_work_rules.h"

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

namespace rules = frontend::level_editor::rules;

// The editor's history as level_editor_undo.cpp keeps it: step ids that only grow, the oldest dropped past the depth,
// the saved point a step id (0: an empty history) - and whether the editor says "saved" (the history's top is the
// saved point and the point still counts).
struct History {
    std::vector<uint64_t> undo;
    std::vector<uint64_t> redo;
    uint64_t next = 0;
    uint64_t saved_top = 0;
    bool saved_valid = true;
    int depth = rules::kDefaultUndoDepth;
    bool apply_rule = true; // (false: the history before EDSAFE - the saved point never lost by a drop)

    [[nodiscard]] uint64_t top() const { return undo.empty() ? 0U : undo.back(); }
    void push()
    {
        undo.push_back(++next);
        redo.clear();
        while (static_cast<int>(undo.size()) > rules::undo_depth(depth)) {
            if (apply_rule && rules::trim_loses_saved_point(saved_valid, saved_top, undo.front())) {
                saved_valid = false;
            }
            undo.erase(undo.begin());
        }
    }
    void save()
    {
        saved_top = top();
        saved_valid = true;
    }
    void step_back()
    {
        redo.push_back(undo.back());
        undo.pop_back();
    }
    [[nodiscard]] bool says_saved() const { return saved_valid && top() == saved_top; }
};

void check_history()
{
    expect(rules::undo_depth(0) == rules::kLeastUndoDepth, "undo depth: below the least is the least");
    expect(rules::undo_depth(1000000) == rules::kMostUndoDepth, "undo depth: above the most is the most");
    expect(rules::undo_depth(rules::kDefaultUndoDepth) == rules::kDefaultUndoDepth && rules::kDefaultUndoDepth > 64,
           "undo depth: the default is kept, and deeper than the old 64");

    for (const bool rule : {false, true}) {
        History history;
        history.apply_rule = rule;
        history.depth = rules::kLeastUndoDepth;
        history.save(); // (saved with nothing done: an empty history)
        for (int i = 0; i < rules::kLeastUndoDepth + 1; ++i) {
            history.push();
        }
        while (!history.undo.empty()) {
            history.step_back();
        }
        // (before the rule: the emptied history equals the empty saved point - "saved" while a dropped step's change
        // is still in the level; the rule's run must not say so)
        expect(history.says_saved() == !rule, rule ? "a dropped step below the saved point: undone to the bottom, not saved"
                                                   : "(before the rule) the emptied history counted as saved");
    }

    History above;
    above.depth = rules::kLeastUndoDepth;
    for (int i = 0; i < 3; ++i) {
        above.push();
    }
    above.save(); // (saved at the third step)
    for (int i = 0; i < 3; ++i) {
        above.push();
    }
    for (int i = 0; i < 3; ++i) {
        above.step_back();
    }
    expect(above.says_saved(), "undone back to the saved step: saved");
    History dropped;
    dropped.depth = rules::kLeastUndoDepth;
    for (int i = 0; i < 3; ++i) {
        dropped.push();
    }
    dropped.save();
    for (int i = 0; i < rules::kLeastUndoDepth; ++i) {
        dropped.push(); // (the saved step dropped off the bottom)
    }
    expect(!dropped.saved_valid, "the saved step itself dropped: the saved point is lost");
    History kept;
    kept.depth = rules::kLeastUndoDepth;
    for (int i = 0; i < rules::kLeastUndoDepth; ++i) {
        kept.push();
    }
    kept.save(); // (saved at the top)
    kept.push(); // (the bottom step - below the saved one - dropped)
    expect(kept.saved_valid, "a step below the saved one dropped: the saved point kept");
    kept.step_back();
    kept.step_back();
    expect(!kept.says_saved(), "undone past the saved step: not saved");
    kept.undo.push_back(kept.redo.back());
    kept.redo.pop_back();
    expect(kept.says_saved(), "redone back to it: saved");
    expect(!rules::trim_loses_saved_point(true, 5, 4), "a dropped step below a later saved point - id 4 under 5 - ...");
    expect(rules::trim_loses_saved_point(true, 4, 4) && rules::trim_loses_saved_point(true, 0, 4),
           "... the saved step itself, or an empty-history save, is lost by its drop");
    expect(!rules::trim_loses_saved_point(false, 0, 4), "no saved point: nothing to lose");
}

void check_labels()
{
    expect(std::strcmp(rules::change_label(rules::Tool::kMove), "Move") == 0, "a move drag: Move");
    expect(std::strcmp(rules::change_label(rules::Tool::kRotate), "Rotate") == 0, "a turn: Rotate");
    expect(std::strcmp(rules::change_label(rules::Tool::kScale), "Scale") == 0, "a scale: Scale");
}

void check_view()
{
    rules::ViewState state;
    state.sectors = {0x12345678U, 0xABCDEF01U};
    state.objects = {0x00000042U};
    state.gizmos = {0xFFFFFFFFU};
    const std::string text = rules::view_text(state);
    rules::ViewState back;
    expect(rules::read_view(text, &back) && back.sectors == state.sectors && back.objects == state.objects &&
               back.gizmos == state.gizmos,
           "the view's hidden state written and read back");
    expect(rules::view_file_name(0x0123ABCDU) == "0123ABCD.view.txt", "its file: <scene>.view.txt");
    rules::ViewState later;
    expect(rules::read_view("thug2-decomp view 1\r\nsector 00000001\nlayer 5 6\nobject zz\ngizmo 2\nsector 00000001\n",
                            &later) &&
               later.sectors == std::vector<uint32_t>{1U} && later.objects.empty() &&
               later.gizmos == std::vector<uint32_t>{2U},
           "a later version's lines and bad ids skipped, repeats once");
    rules::ViewState none;
    expect(!rules::read_view("sector 00000001\n", &none) && rules::view_empty(none), "not a view file: nothing hidden");
    expect(rules::view_empty(rules::ViewState{}) && !rules::view_empty(state), "an empty state is empty");
}

} // namespace

// Every check above; the number that failed.
int work_checks()
{
    check_history();
    check_labels();
    check_view();
    std::printf("work rules: %d checks, %d failed\n", g_checked, g_failed);
    return g_failed;
}
