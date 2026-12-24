#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "editor/level_editor_set_rules.h"

struct ImFont;

namespace frontend::level_editor::goal_edit {
struct Goal;
}

// NOT ORIGINAL - the level editor's sets (ours; see level_editor.h - round EDSETS, the audit's G1): named groups of
// the level's things that are made or taken away as a whole, as THUG2's goals do with their extra ramps. Read from
// the converted THPS4 careers (College's, San Francisco's and the Zoo's) and THUG2's own goal scripts
// (goal_utilities.qb's goal_create_geo_prefix / goal_kill_geo_prefix / goal_create_proset_geom): a goal's extra pieces
// are ordinary nodes, named by a prefix (ProSet1_..., G_Counter2_PinkElephant...), without CreatedAtStart; the goal's
// scripts run `create prefix=<p>` when it starts and `kill prefix=<p>` when it ends. Nothing here is a mechanism of the
// editor's own: a set IS such a prefix (level_editor_set_rules.h), so it plays the same in the edited copy, in a
// baked level (tools/game/apply_layout.ts) and in any script that names it.
//
// What can be in a set: what the engine's create / kill switch (game/commands/node_object_cfuncs.cpp's
// create_from_node / kill_from_node_name):
//   - scenery - a level piece or a copy: its member is a copy of it named <set>_pieceNN (a `clone` whose checksum is
//     that name's, with id= in its record) and a LevelGeometry node of that name in the editor's overlay (owned here:
//     `setpiece` records), which Create shows and Kill takes away with its collision; a level piece put in a set
//     becomes such a copy in its place, the piece itself hidden (one undo step);
//   - the editor's own nodes - rails, ladders and ledges drawn (the whole rail: every point renamed), proximity nodes,
//     sound emitters, lights, team flags - renamed <set>_<stem> (level_editor_names.h: every record that names them
//     follows).
// Not: restarts, crowns, paths, cameras, goal points and trigger boxes (Create and Kill do nothing to them), and the
// level's own nodes (its scripts call them by name - put a copy in the set instead).
//
// When a set is there:
//   - editing: always (every set made when the editor starts), unless "Show as in goal" takes it away to look (not
//     saved, put back when the editor starts again);
//   - playing the edited copy (the editor stopped, or the level picked as EDITED): each set as it starts - on, or taken
//     away by its own Kill (ed_set_off_<set>); a goal that owns it then makes / takes it away (level_editor_goals.h:
//     Appears during / Hidden during / Keep after beating, its start and deactivate hooks);
//   - baked: its members' nodes without CreatedAtStart when it starts off (apply_layout.ts).
// The scripts are written here as QB (editor\thug2_decomp_sets.qb, made again when the sets or the goals in play
// change): ed_set_on_<set> / ed_set_off_<set> (create / kill prefix="<set>_") and each goal's ed_goalsets_<n>_start /
// ed_goalsets_<n>_end.
// Layout records: nodeset / setpiece (level_editor_set_rules.h) - an older reader skips them (the copies and renamed
// nodes stay, always there).
namespace frontend::level_editor::sets {

// Registers the layout's records; once (level_editor.cpp's prepare_all).
void prepare_all();
// The sets now (in order) and one by name (letter case aside; null: none).
const std::vector<set_rules::Set>& all_sets();
const set_rules::Set* find_set(const std::string& name);
std::vector<std::string> set_names();
// The members of a set now (node names - pieces and the editor's nodes).
std::vector<std::string> members(const std::string& set);

// Changes - each one undo step (the layout put in place again); `message` says what happened or why not.
bool make_set(const std::string& name, bool starts_on, std::string* message);
bool delete_set(const std::string& name, std::string* message);
bool rename_set(const std::string& name, const std::string& to, std::string* message);
bool set_starts_on(const std::string& name, bool on, std::string* message);
// The selection put in `set` (scenery: copies in its place; the editor's nodes renamed) / taken out of its set.
bool add_selection(const std::string& set, std::string* message);
bool remove_selection(std::string* message);
// Editor only (not saved): the set taken away as a goal would take it, or shown again.
bool preview(const std::string& name, bool shown, std::string* message);
bool previewed_off(const std::string& name);
// A set's copy taken away by its set now (the game playing it, or Show off) - not deleted: the layout keeps it.
bool keeps_hidden(uint32_t sector);

// The editor starting (every set made, to edit) / stopping (each set as it starts; the goals' hooks defined).
void kickoff();
void halt();
// The Outliner's clicks done (level_editor_keys.cpp, each frame the editor runs).
void tick_frame();
// The goals in play changed (level_editor_goals.cpp): their hooks' scripts defined again.
struct GoalHooks {
    int index = 0;           // its play number: CreatedGoal<index>, ed_goalsets_<index>_start / _end
    std::string goal_id;     // CreatedGoal<index>
    set_rules::GoalSets sets;
};
void define_goal_hooks(const std::vector<GoalHooks>& goals);
// A goal's link to a set (one undo step): none, Appears during (the set then starts off) or Hidden during (starts on);
// and Keep after beating.
enum class Link : uint8_t { kNone, kAppear, kHidden };
bool link_goal(const std::string& goal_id, const std::string& set, Link link, std::string* message);
bool set_keep(const std::string& goal_id, bool keep, std::string* message);
// The goal panel's Sets rows (level_editor_goals_ui.cpp).
void goal_section(const goal_edit::Goal& goal);
// The hooks' script names for a goal of play number `index`.
std::string start_hook(int index);
std::string end_hook(int index);

// The Outliner's Sets section (the sets, their members, on at start, Show as in goal, Add / Remove selection).
void outliner_section(ImFont* small_font);
// `fe editor set ...` (automation, level_editor_shell.cpp): list | make <name> [on|off] | delete <name> |
// rename <name> <to> | start <name> on|off | add <name> | remove | link <goal> <set> appear|hidden|none |
// keep <goal> on|off | preview <name> on|off | members <name> | run <name> on|off.
std::string automation(const std::vector<std::string>& words);

} // namespace frontend::level_editor::sets
