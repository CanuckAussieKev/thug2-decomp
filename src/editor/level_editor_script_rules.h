#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

// NOT ORIGINAL - the level editor's script file and its blocks, the parts that need no game (ours; see
// level_editor_script.h - round EDSCRIPT, the audit's G4 / G5 / G3): the blocks' records, the TypeScript they and the
// script goals are written as, the file's generated regions merged with what the modder wrote by hand, the scripts a
// file defines and a compile error's line. Proved by the editor's check program (src/editor/check/script_checks.cpp).
//
// How Neversoft made the goals that change a level (THPS4's San Francisco seals and fish, read from the converted
// scripts): objects whose scripts register event handlers (Obj_SetException ex=EX_SEAL_GO_1 scr=...), proximity
// triggers whose scripts move a payload (Obj_MoveToRelPos, Obj_WaitMove) and send another object its event
// (SendException), and a plain counter goal those scripts add to (GoalManager_GotCounterObject). A block is one of
// those pieces: WHEN something happens to its owner, THEN its steps run, in order, on the owner.
namespace frontend::level_editor::script_rules {

// (round QEDIT) The language of a level's script file: TypeScript (<key>.editor.ts, docs/qb-ts.md) or Q - NeverScript's
// text (<key>.editor.ns, docs/q-editing.md), what vanilla THUG2's and THUGPRO's modders write. The two are kept in
// step: the one saved is compiled to the .qb, the other made again from it (regenerate below).
enum class Lang : uint8_t { kTs, kQ };

struct Vec3 {
    float x = 0.0F, y = 0.0F, z = 0.0F;
};

// --- blocks ---------------------------------------------------------------------------------------------------------

// When a block runs. The object ones are the owner's event handlers (Obj_SetObjectException - engine/objects/
// object_exceptions.h): near / touched are THUG2's proximity events (Obj_SetInnerRadius -> ObjectInRadius,
// Obj_SetInnerAvoidRadius -> ObjectInAvoidRadius), hit the peds' PedHitByProjectile, event a named event another
// block (or any script) sends with SendException. Entered: the owner is a trigger volume (its TriggerScript is the
// block's script). The goal ones: a script goal's start / success / fail hooks spawn it.
enum class When : uint8_t { kNear, kTouched, kEntered, kHit, kEvent, kGoalStarted, kGoalWon, kGoalLost };
constexpr int kWhens = 8;
const char* when_word(When when);  // the record's: near, touched...
const char* when_title(When when); // the menu's: "Skater Comes Near"...
bool when_from_word(const std::string& word, When* when);
// Whether the owner has to be an object (its handlers are on it).
bool when_needs_object(When when);
bool when_is_goal(When when);

// What a step does. On the owner unless it names a target object (anim, sound, path and move only); a move or anim of
// the owner waits for itself (Obj_WaitMove, Obj_WaitAnimFinished), one of a target doesn't.
enum class Do : uint8_t { kAnim, kSound, kPath, kMove, kSetOn, kSetOff, kSend, kCount, kSay, kWait };
constexpr int kDos = 10;
const char* do_word(Do what);
const char* do_title(Do what);
bool do_from_word(const std::string& word, Do* what);
// Whether it acts on an object (the owner or its target).
bool do_needs_object(Do what);
// What the object it acts on must have for the step's command to do anything: Obj_MoveToRelPos / Obj_FollowPath
// move the object's motion component, Obj_PlayAnim plays on its animation component (an object without one -
// a level object - has the command skipped).
enum class Needs : uint8_t { kNothing, kMotion, kAnimation };
Needs do_needs(Do what);

constexpr float kDefaultRadius = 10.0F; // feet (the scripts give the proximity radii in feet)
constexpr float kDefaultSpeed = 10.0F;
constexpr std::size_t kMaxSayText = 99;

struct Step {
    Do what = Do::kWait;
    std::string target; // anim / sound / path / move: another object ("" the owner); send: the object sent to
    std::string name;   // anim, sound, path (its first node), set, event, goal
    std::string text;   // say
    Vec3 offset;        // move
    float amount = 0.0F; // move / path: the speed; wait: seconds
    bool cycle = false;  // anim: loop it
    // (round EDSCRIPT2) move / path of the owner: a ped walks on along its own path once there (Ped_StartMoving, as
    // the stock scripts do after a ped's own stop - AU_STATECONTROL_MetalDetect_Standing); record word "walk"
    bool walk_on = false;
};

struct Block {
    std::string id;    // ed_blockNN: its script's name
    std::string owner; // the object (or trigger volume) it belongs to
    When when = When::kNear;
    float radius = kDefaultRadius; // near / touched
    std::string event;             // event: the event's name
    std::string goal;              // the goal ones: the goal's id
    std::vector<Step> steps;
};
bool same_block(const Block& a, const Block& b);

// A name the scripts can use (an event, a target): letters, digits and '_', a letter first, at most 63.
bool valid_name(const std::string& name);
// A say text as a record keeps it: no '"', ';', '#', '\\' or control characters, at most kMaxSayText.
std::string clean_say(const std::string& text);

// The record (after the word "block") and one read (false and `why`: malformed):
//   block <id> owner=<name> when=<word> [radius=<feet>] [event=<name>] [goal=<id>] do="<step>;<step>..."
// a step: <verb>[@<target>] <args> - anim <name> [cycle] | sound <name> | path <node> <speed> | move <x>,<y>,<z> <speed>
// | seton <set> | setoff <set> | send <event> <object> | count <goal> | say <text> | wait <seconds>
std::string block_record(const Block& block);
bool read_block_record(const std::string& text, Block* out, std::string* why);
std::string step_text(const Step& step);
bool read_step(const std::string& text, Step* out, std::string* why);
// A fresh block id (ed_block01...) not in `blocks`.
std::string fresh_block_id(const std::vector<Block>& blocks);
// What is wrong with a block, given what the level has ("" nothing): `is_object` a thing that takes object events and
// commands, `is_trigger` an editor trigger volume, `is_goal` a script goal's id.
struct Facts {
    std::function<bool(const std::string&)> is_object;
    std::function<bool(const std::string&)> is_trigger;
    std::function<bool(const std::string&)> is_goal;
    std::function<bool(const std::string&)> is_counter_goal;
    std::function<bool(const std::string&, Needs)> has; // the object has what the step needs (unset: not checked)
};
std::string block_problem(const Block& block, const Facts& facts);

// --- script goals (the TypeScript their add script is) ------------------------------------------------------------

struct Cam {
    Vec3 target, position; // virtual_cam's targetOffset / positionOffset (level_editor_cameras.h)
};
struct GoalScript {
    std::string id;            // its goal manager name
    std::string kind;          // the record's word (counter, collect, gaps, race, score, trickspot)
    std::string params_global; // the type's generic parameters (Goal_Counter_GenericParams...)
    std::string name, text, win;
    int time = 0, count = 0, score = 0, reward = 0, laps = 1;
    std::string pro_node, restart_node;
    std::vector<std::string> checkpoints; // race: its waypoints' nodes
    std::vector<std::string> collect;     // collect: the objects
    std::vector<std::string> gaps;        // gaps: the gaps (any of the level's: each one's <GapID>_Success event)
    std::string trick_set;                // trickspot: the set whose pieces are tricked
    bool locked = false;                  // unlocked by another goal
    std::vector<std::string> unlocks;     // the goals its win unlocks
    bool has_start_cam = false, has_win_cam = false;
    Cam start_cam, win_cam;
    // the blocks its hooks spawn (when started / won / lost): the block's script and its owner if it's an object
    struct Spawn {
        std::string script, object;
    };
    std::vector<Spawn> on_start, on_won, on_lost;
    // the sets it owns (level_editor_sets.h): made (true) / taken away at its start, and put back as they start at its
    // end (its deactivate hook); keep - after a win, left as the goal had them (looked at a frame later: the win is
    // recorded after the deactivate hook runs)
    struct SetOp {
        bool create = false;
        std::string set;
    };
    std::vector<SetOp> start_sets, end_sets;
    bool keep_sets = false;
};

// --- the file ---------------------------------------------------------------------------------------------------------

// A region the editor writes: `// editor:begin <kind> <key> #<hash>` ... `// editor:end <kind> <key>` - the hash is of
// the body as written, so a body that doesn't hash to it was edited by hand and is left as it is.
struct Region {
    std::string kind, key, body;
};
uint32_t text_hash(const std::string& text);

// The TypeScript of the regions. `path_nodes`: a path's nodes from its first (the move goes through each);
// `is_object`: an object (its own commands are members - Obj_PlaySound - else the global ones).
struct Writer {
    std::function<std::vector<std::string>(const std::string&)> path_nodes;
    std::function<bool(const std::string&)> is_object;
    // (round EDSCRIPT2) Whether the object walks a path of its own (a ped: its ped logic moves it every frame - an
    // Obj_MoveToRelPos / Obj_MoveToNode alone is overridden at once). A Move or Path step on one stops its walk first
    // (Ped_StopMoving, as the stock scripts do before a ped's own moves - BO_STATECONTROL_drummer_drumstanding,
    // ped_walker_hit_dead_end); it stays where the block put it.
    std::function<bool(const std::string&)> walks_path;
    Lang lang = Lang::kTs; // (round QEDIT) the file's language: the regions written in it
};
Region block_region(const Block& block, const Writer& writer);
Region setup_region(const std::vector<Block>& blocks, Lang lang = Lang::kTs);
Region goal_region(const GoalScript& goal, Lang lang = Lang::kTs);
// The commands region (`const { ... } = cmd;`) binding every command the others call - but those the file's own lines
// bind already (`bound_elsewhere`: script_text::own_bound_names; round EDHINTS): the compiler takes a name bound twice,
// TypeScript - VS Code, tsc - refuses it ("Cannot redeclare block-scoped variable"), and the file's own header binds
// Wait.
Region commands_region(const std::vector<Region>& regions, const std::set<std::string>& bound_elsewhere = {});
// The scripts the editor generates and runs.
constexpr const char* kSetupScript = "ed_script_setup";
std::string goal_add_script(const std::string& goal);

struct Merged {
    bool ok = false;
    std::string text;
    std::vector<std::string> by_hand; // "<kind> <key>" of each region kept as hand-edited
    std::string why;                  // (not ok) what is wrong with the file
};
// The file with `regions` written in: each region of the file that hashes as written is replaced by the new one of its
// kind and key (or dropped when there is none); one edited by hand is kept; new ones go after the last (the commands
// first, after the file's header). Everything outside the regions is kept as it is. `header`: a new file's top.
Merged merge_file(const std::string& existing, const std::vector<Region>& regions, const std::string& header);
// (round EDSCRIPTPANEL) The file's regions as the Script panel shows them: each one's kind and key, its begin and end
// lines (from 1), whether it was edited by hand (its body no longer hashes to its marker, as merge_file decides) and
// its label (the body's first line when it is a comment - "TRG_Ped_Soldier: Skater Comes Near" -, else "<kind> <key>").
// A file merge_file would refuse gives the regions up to the fault.
struct FileRegion {
    std::string kind, key;
    int begin_line = 0, end_line = 0;
    bool by_hand = false;
    std::string label;
};
std::vector<FileRegion> file_regions(const std::string& text);
// (round EDSCRIPTPANEL) `text` without the region "<kind> <key>" (its begin line to its end line): what Write Again
// takes out before the editor writes the region again. False: no such region.
bool drop_region(std::string* text, const std::string& region);
// A new file's top (TypeScript: the imports and a line for the modder's own commands; Q: its comments alone).
std::string file_header(const std::string& title, Lang lang = Lang::kTs);
// (round EDSCRIPT2) Whether the level's script file may be written, compiled or loaded now: a level up (`key`, its
// copy key, not 0), layouts not refused, and its edited copy's layout in place (`layout_in_place`:
// layout::editing_copy()). The level's scene is up a while before its layout is put in place; written then, the file
// had no blocks or goals yet and lost its regions (one edited by hand kept, its commands region gone: the file didn't
// compile until the layout came and wrote it again).
bool may_use_file(uint32_t key, bool refused, bool layout_in_place);
// (round EDSCRIPT2) The file's loops that can never wait: a `while (true)` (QB's begin / repeat without a count) whose
// body has no break or return and calls nothing that may wait - a command whose name has "wait" in it, or a script
// (`is_command`: the name is a C function - it returns at once). One runs its whole body again in the same frame, for
// ever: the game freezes, as the original's would. Each "<script>, line <n>" (n from 1).
// (round QEDIT) In Q: `while { ... }` with no count after it, read the same way (a statement's command its first word).
std::vector<std::string> endless_loops(const std::string& text, const std::function<bool(const std::string&)>& is_command,
                                       Lang lang = Lang::kTs);
// The scripts the file defines (script("<name>", ...) / Q's `script <name>` at a line's start), in order.
std::vector<std::string> script_names(const std::string& text, Lang lang = Lang::kTs);
// A compile's output read for its fault: the line and the message (false: none found) - compile_qb's
// "<file>.ts:<n>: ...", tools/qbjs/q_text.ts's "<file>.ns:<n>: ..." and NeverScript's "ERROR <file>(line <n>) - ...".
bool parse_fault(const std::string& output, int* line, std::string* message);
// (round QEDIT) The other language's file made from `plain` - the text the edited file's .qb gives in `lang`, its
// definitions in order and nothing round them (tools/qbjs/q_text.ts) - with `source`'s regions (in `source_lang`) put
// round the definitions each holds (by name), each marked as written, or as edited by hand when it was so in the
// source (its marker's hash not its body's), its first comment line kept; a new file's header (TypeScript: its
// imports with whatever the text uses, its own cmd line binding what the definitions outside the regions call, and
// the commands region the rest). Everything else of the source - its comments, its blank lines - isn't in the .qb and
// doesn't come over: the file edited keeps them, the other is made from the .qb.
std::string regenerate(const std::string& source, Lang source_lang, const std::string& plain, Lang lang, const std::string& title);

} // namespace frontend::level_editor::script_rules
