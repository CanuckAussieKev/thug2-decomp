#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>
#include <array>

#include "editor/level_editor.h"
#include "editor/level_editor_rules.h"

// NOT ORIGINAL - the level editor's small rules that need no game (ours; see level_editor.h): what the transform
// tools, the Content Browser, the thumbnails, Select Similar and the Problems checker decide, kept apart from the
// game so that the editor's check program (src/tests/editor_check.cpp) can prove them. Each says which tool uses it.
namespace frontend::level_editor::rules {

// Scale about a pivot (level_editor_drag.cpp's Scale with Pivot = Centre): where a point that was at `start` when the
// drag began goes once the selection's scale since then is `reached` along `axes` (unit axes) - from the drag's start,
// never from where the last update left it (a scale held at its limit leaves the places where they are).
V3 spread_from_pivot(V3 start, V3 pivot, std::span<const V3, 3> axes, V3 reached);

// A move kept on one axis (a drag along an arrow, or with X / Y / Z typed): `wanted` brought onto the line through
// `start` along the unit `axis` (its nearest point) - surface and vertex snapping too.
V3 along_axis(V3 start, V3 axis, V3 wanted);

// A fresh name: `stem` and two or more digits, the first that `taken` refuses not, trying from `*next` (1 at the
// start) and leaving `*next` past the name given - a run of names made one after another (Auto Rails' hundreds of
// points) tries each number once, not every number from 1 again. Empty when every number to 99999 is taken.
std::string fresh_name_from(const std::string& stem, const std::function<bool(const std::string&)>& taken, int* next);

// A thumbnail cell (level_editor_thumbs.cpp): drawn, or failed (when) - a failed one is tried again after `delay`
// frames; one drawn is not drawn again.
struct ThumbCell {
    bool drawn = false;
    bool failed = false;
    uint64_t failed_at_ = 0;
};
bool thumb_due(const ThumbCell& cell, uint64_t frame, uint64_t delay);
void note_thumb(ThumbCell* cell, bool drew, uint64_t frame);

// A Content Browser drop waiting for its pack to be cut out (level_editor_content.cpp): the piece it waits for and
// the level it was dropped into (layout::level_loads() then). When a cut-out ends: placed if it was its piece's and
// worked in the same level; lost if its piece's failed; stale once another level is up; else it waits on.
struct DropTicket {
    std::string piece; // (the piece's key)
    int level_loads_ = 0;
};
enum class DropFate : uint8_t { kWait, kPlace, kLost, kStale };
DropFate drop_fate(const DropTicket& ticket, const std::string& finished, bool worked, int level_loads_now);

// Select Similar "mesh" (level_editor_organize.cpp): a mesh's signature from its vertices - the same for the same
// mesh wherever it stands and however it is turned (the vertex count and the vertices' distances from their middle,
// to a hundredth of a unit), different for different meshes; 0 for none.
uint32_t mesh_signature(std::span<const V3> vertices);

// Two names the same, letter case aside (as the game's checksums take them - ASCII letters only, whatever the
// locale); and their order so (-1 / 0 / 1: the C runtime's _stricmp, in standard C++).
bool same_name(const std::string& a, const std::string& b);
int compare_names(const std::string& a, const std::string& b);
// The Problems checker: the names given more than once (letter case aside), each once in the order first met; and
// the names of `wanted` not in `have` (letter case aside).
std::vector<std::string> duplicate_names(const std::vector<std::string>& names);
std::vector<std::string> missing_names(const std::vector<std::string>& wanted, const std::vector<std::string>& have);
// (EDSETS, B18) Each of `names` that is `from` (letter case aside) made `to`: how many were.
int renamed_in_list(std::vector<std::string>* names, const std::string& from, const std::string& to);

// A CTF flag set is made as two nodes, the flag and `<flag>_Base` (level_editor_place.cpp), and goes as one: the other
// half of `name` among `names` (letter case aside; "" when it has none there). `is_flag_set` says whether a name is a
// flag set's flag.
std::string flag_set_partner(const std::vector<std::string>& names, const std::string& name,
                             const std::function<bool(const std::string&)>& is_flag_set);

// The clipboard's first line (level_editor_clip.cpp) ends with where the copied selection stood - " @ x y z" - so
// that Paste can put it at the cursor; read back from that line (false: a clip without it, pasted in place).
std::string clip_anchor_text(V3 at);
bool read_clip_anchor(const std::string& first_line, V3* at);

// A turn as one turn about a unit axis (Replace Selection carries a piece's free turn as that): false when it is no
// turn (within a millionth of a radian).
bool axis_angle_of(const Orientation& turn, V3* axis, float* radians);

} // namespace frontend::level_editor::rules
