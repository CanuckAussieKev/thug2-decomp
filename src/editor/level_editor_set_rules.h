#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// NOT ORIGINAL - the level editor's sets and names, the parts that need no game (ours; see level_editor_sets.h and
// level_editor_names.h): what a set's name may be, which nodes it holds, the names a node gets going into or out of a
// set, a name changed everywhere a layout's text uses it, and what a goal that owns sets does to them at its start and
// its end. Proved by the editor's check program (src/editor/check/editor_check.cpp).
//
// A set is the engine's own name prefix (src/engine/script/node_prefixes.cpp): THUG2 knows a node by the part of its
// name before each '_', so `create prefix="Ramps_"` / `kill prefix="Ramps_"` make or take away every node named
// Ramps_<anything> - rails, objects, level geometry, proximity nodes, emitters, lights - exactly as College's and the
// Zoo's extra-ramp goals do with ProSet1_ ... ProSet7_ (their nodes not made at start, the goal scripts creating and
// killing the prefix). So a set member's node is named <set>_<stem>; joining a set renames it, leaving it renames it
// back to ed_<stem> (the editor's own stem).
namespace frontend::level_editor::set_rules {

constexpr std::size_t kMaxSetName = 20; // (a member's name, <set>_<stem>, stays within a node name's 63)

// A set's name: 1-20 letters and digits, a letter first; not "TRG" (the engine never makes it a prefix) and not "ed"
// (the editor's own nodes are ed_<stem>: they would all be its members). `why` says what's wrong.
bool valid_set_name(const std::string& name, std::string* why = nullptr);

// Whether `node` is named as a member of `set` (<set>_..., letter case aside - the checksums take no case).
bool is_member(const std::string& node, const std::string& set);
// The set of `sets` that `node`'s name puts it in ("" none; the longest name when two match).
std::string set_of(const std::string& node, const std::vector<std::string>& sets);
// The node's stem: its name without ed_ or its set's <set>_ (the name itself when it has neither).
std::string stem_of(const std::string& node, const std::vector<std::string>& sets);
// Its name in `set` (<set>_<stem>) and out of any set (ed_<stem>).
std::string name_in_set(const std::string& node, const std::string& set, const std::vector<std::string>& sets);
std::string name_out_of_set(const std::string& node, const std::vector<std::string>& sets);

// A layout's text with the node `from` named `to` everywhere it's referred to: the name as a whole word (letters,
// digits and '_' around it are part of a word - ed_rail01 isn't ed_rail010 or ed_rail01Script) and its checksum as 8
// hex digits or 0x and 8 hex digits (the records that name a node by checksum - labels, locks, groups). Letter case
// aside for the name. `count`: how many were changed.
std::string renamed_in_text(const std::string& text, const std::string& from, const std::string& to, uint32_t from_checksum,
                            uint32_t to_checksum, int* count = nullptr);

// The sets a goal owns: shown while it runs (Appears during), taken away while it runs (Hidden during), and whether
// they stay as the goal left them once it's beaten (Keep after beating - the pro sets' rule: College's roof ramps stay
// built).
struct GoalSets {
    std::vector<std::string> appear;
    std::vector<std::string> hidden;
    bool keep = false;
};
bool empty(const GoalSets& sets);
// Why the links can't be (a set in both lists, a set named twice); empty when they can.
std::string links_problem(const GoalSets& sets);
// One create / kill of a set's prefix.
struct SetOp {
    bool create = false;
    std::string set;
};
// The goal starting: each Appears-during set made, each Hidden-during set taken away.
std::vector<SetOp> start_ops(const GoalSets& sets);
// The goal ending (won, lost or left - unless it was won and keeps them): each set it owns back as the level starts it
// (`starts_on`: whether a set is there at the start).
std::vector<SetOp> end_ops(const GoalSets& sets, const std::function<bool(const std::string&)>& starts_on);

// The layout records (editor-only words an older reader skips):
//   nodeset <name> on|off      a set, and whether it's there when the level starts
//   setpiece <name>            a scenery piece in a set: the copy whose checksum is the name's (its `clone` record's
//                              id=) and the level geometry node of that name that the prefix finds
struct Set {
    std::string name;
    bool starts_on = true;
};
std::string set_record(const Set& set);
bool read_set_record(const std::string& line, Set* set);
std::string piece_record(const std::string& piece);
bool read_piece_record(const std::string& line, std::string* piece);

} // namespace frontend::level_editor::set_rules
