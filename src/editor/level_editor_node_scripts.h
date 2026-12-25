#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include "editor/level_editor_node_script_rules.h"

// NOT ORIGINAL - the level editor's script on a node's TriggerScript, the game side (ours; the rule and the pure
// parts: level_editor_node_script_rules.h).
//
// Each owner of a part (the chains' speed-ups, the triggers on a node) says which nodes it wants what on (set_parts);
// apply() then puts ed_node_<node> on each such node - its own component, after any shared one (it counts) - and
// defines the scripts through the game's own loader (the file "editor\thug2_decomp_nodescripts.qb") when they change.
// The node's script before is kept: put back when nothing is wanted on the node any more. A node whose TriggerScript
// was changed under ours (a field edit - level_editor_fields.h - writes the node's own) gets the new one as its own
// script, called first, and ours on top again. A node whose structure was made again (the overlay registered again) is
// taken afresh. Where the edited copy doesn't play (layout::copy_play_refused) nothing is put on.
namespace frontend::level_editor::node_scripts {

// What `part` puts on each node (by name; empty: none). Applied at the next apply().
void set_parts(Part part, const std::map<uint32_t, std::vector<uint8_t>>& by_node);
// Once a frame and after every change of parts.
void apply();
// The node's own script under ours (true: ours is on it; `script` 0: it had none).
bool own_script(uint32_t node, uint32_t* script);
// The level going: every node put back while its array is the one loaded, everything forgotten.
void forget_level();

} // namespace frontend::level_editor::node_scripts
