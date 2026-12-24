#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// NOT ORIGINAL - the level editor's script on a node's TriggerScript, its pure parts (ours; the game side is
// level_editor_node_scripts.h).
//
// A level's rail points and pieces run their node's TriggerScript when the skater lands on the rail's segment or lips
// on the piece (ActivationZoneModule::get_trigger_node 0x00434A60 reads the node's TriggerScript then - BO's
// TRG_Rail_Wire104Script ends the RiboffLip gap on a rail, BO_BarrierQP85Script starts it on a piece). The editor hangs
// its own things on such a node - a rail speed-up (level_editor_chains.h), a gap end (level_editor_triggers.h, a
// trigger `on=` the node) - through ONE script per node, ed_node_<node>: the node's own script before (the level's, or
// a field edit's) called first with the arguments passed on, then each part in a fixed order. One script, one owner of
// the node's TriggerScript: two things on the same rail point never wrap each other.
namespace frontend::level_editor::node_scripts {

// What may be put on a node, in the order the script runs them.
enum class Part : uint8_t { kSpeed, kTrigger };
constexpr std::size_t kParts = 2;
using Parts = std::array<std::vector<uint8_t>, kParts>; // each: compiled .qb statements (a line each, ending 01)

// "ed_node_" and the node's checksum in 8 hex digits.
std::string script_name(uint32_t node);

// The body: [16 <original> 2C 01] (the node's own script, <...> passed on; none when 0) and the parts in order.
std::vector<uint8_t> body(uint32_t original, const Parts& parts);

struct Script {
    uint32_t node = 0;
    uint32_t original = 0;
    Parts parts;
};
// A .qb image of the scripts ("script <name> ... endscript" each, then their names: 2B <checksum> <text> 00, then 00).
std::vector<uint8_t> qb_file(const std::vector<Script>& scripts);

// Whether a node has anything to put on it.
bool any_part(const Parts& parts);

} // namespace frontend::level_editor::node_scripts
