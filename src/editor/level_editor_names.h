#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// NOT ORIGINAL - the level editor's node names (ours; see level_editor.h - round EDSETS, the audit's F5): the nodes
// the editor added are renamed, and every record of the layout that names them follows - links of other points and
// paths, groups, labels, locks, a trigger's target, a goal's restart... - because the rename is made on the layout's
// text (level_editor_set_rules.h renamed_in_text: the name as a word and its checksum) and the layout put in place
// again as one undo step, the way Undo puts a whole-layout step back. The game sees the new name at once: the
// overlay's nodes are made again from it.
//
// Not renamed: the level's own nodes (its scripts call them by name), a goal's points and play nodes (named after the
// goal), the team nodes the game finds by name (TRG_CTF_*, TRG_Flag_*) and a set's scenery pieces (named by their
// set - level_editor_sets.h).
namespace frontend::level_editor::names {

// The name of a node the editor added (empty: not one).
std::string added_name(uint32_t node);
// Why `node` keeps its name (nullptr: it can be renamed).
const char* why_fixed(uint32_t node);
// Why `to` can't be a node's new name (nullptr: it can) - `renaming`: the names being changed at the same time.
const char* why_not_name(const std::string& to, const std::vector<std::string>& renaming);
// A layout's text with each pair's first name changed to its second.
std::string renamed(const std::string& text, const std::vector<std::pair<std::string, std::string>>& pairs);
// The renames made as one undo step `label` (false and `message` why: a name fixed or taken, not in a level).
bool rename(const std::vector<std::pair<std::string, std::string>>& pairs, const char* label, std::string* message);
// One node (a chain's point by itself: its neighbours' links follow).
bool rename_node(uint32_t node, const std::string& to, std::string* message);

// (F5) The fields of a node the editor added: edited like any node's (the Inspector's field edits, `set` records) -
// except the ones its `node` record holds (restart_types; a light's Color, Brightness, InnerRadius, OuterRadius; a
// sphere's Radius: changed in that record, one undo step) and the ones that make it what it is (Name, Class, Type, Pos,
// Angles, Links - and every field of a rail's point, a goal's or a set's node, which their own tools keep).
enum class AddedField : uint8_t { kField, kNodeRecord, kRefused };
AddedField added_field(uint32_t node, uint32_t key, const char** why);
// A field of the node record set (`text`: as the Inspector types it - names comma-separated, numbers). False and
// `message` why.
bool set_in_node_record(uint32_t node, uint32_t key, const std::string& text, bool removed, std::string* message);
// The restart types an added restart can have, in the Inspector's order (level_editor_spots_ui.cpp).
const std::vector<std::string>& restart_type_names();

// The Inspector's Name row for an added node (level_editor_fields_ui.cpp), and its renames done once a frame
// (level_editor_keys.cpp).
void name_row(uint32_t node);
void tick_frame();

// `fe editor node rename <old> <new>` | `node types <node> <type,type...>` (automation; level_editor_shell.cpp).
std::string automation(const std::vector<std::string>& words);

} // namespace frontend::level_editor::names
