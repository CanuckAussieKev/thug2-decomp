#pragma once

#include <cstdint>
#include <string>
#include <vector>

// NOT ORIGINAL - the level editor's rules that need no game (ours): what keeps the user's work - the undo history's
// depth and its saved point, an undo step's name, what the view hides from one session to the next. Plain C++ only
// (the editor's check program, src/editor/checks, builds them alone).
namespace frontend::level_editor::rules {

// --- the undo history ------------------------------------------------------------------------------------------------

// [editor] undo_depth: how many steps the history keeps (the oldest dropped past it) - 200 by default, 16..2000.
constexpr int kDefaultUndoDepth = 200;
constexpr int kLeastUndoDepth = 16;
constexpr int kMostUndoDepth = 2000;
int undo_depth(int setting);

// The saved point (the step on top of the history when the layout was last saved: its id, 0 for an empty history) and
// a step dropped off the bottom of the history (`trimmed`: its id). Ids only grow. Whether the saved point is lost:
// the dropped step was at or before it - the history can no longer be undone back to the saved layout, so an emptied
// history (or any step below the drop) mustn't count as saved again.
bool trim_loses_saved_point(bool saved_valid, uint64_t saved_top, uint64_t trimmed);

// What a change the editor recorded as a transform is called in Undo History, by the tool that made it.
enum class Tool : uint8_t { kMove, kRotate, kScale };
const char* change_label(Tool tool);

// --- the view (Hide / Isolate / the Outliner's eye) -----------------------------------------------------------------

// What the editor hides in the view - never in the game or the layout - kept for the level from one session to the
// next in thug2-decomp-layouts\<scene>.view.txt:
//   thug2-decomp view 1
//   sector <8 hex digits>     a scenery piece hidden
//   object <8 hex digits>     an object hidden
//   gizmo <8 hex digits>      a node's gizmo hidden
// Other lines (a later version's) are skipped.
struct ViewState {
    std::vector<uint32_t> sectors;
    std::vector<uint32_t> objects;
    std::vector<uint32_t> gizmos;
};
bool view_empty(const ViewState& state);
std::string view_file_name(uint32_t scene); // "<8 hex digits>.view.txt"
std::string view_text(const ViewState& state);
// False: not a view file (no header) - nothing hidden.
bool read_view(const std::string& text, ViewState* state);

} // namespace frontend::level_editor::rules
