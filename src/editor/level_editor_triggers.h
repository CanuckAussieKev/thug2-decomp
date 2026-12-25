#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "base/maths/vec2.h"
#include "editor/level_editor.h"
#include "editor/level_editor_node_create.h"
#include "editor/level_editor_ui.h"
#include "editor/level_editor_walls.h"

namespace goals {
class GapTally;
}

// NOT ORIGINAL - the level editor's trigger volumes, kill zones, teleports and gaps (ours; see level_editor.h - phase 5
// of the plan). Edited levels only: everything here is put in place by the editor or a layout, and plays where the
// edited copy plays (layout::copy_play_refused - offline, or a LAN session's own copy; never online).
//
// How the game's triggers work (the reference build):
//   - A trigger face is a collision face with flag 0x40; with 0x10 too (not collidable) the skater passes through it -
//     a trigger volume (kill zones, water, gap planes). The trigger component's update (0x00434D90: an object that
//     moved since its last frame) casts a feeler from where it was to where it is with set_excluded(0, 0x50) - only faces
//     with both flags - static and movable collision alike (get_hit_shape(1, 0)), its callback 0x00434D70 handing each
//     face hit to 0x00434BF0: the hit's collision object's checksum (CollisionHit +0x34, the feeler's +0x58) is a
//     node's name, and ActivationZoneModule::get_trigger_node (0x00434A60) runs that node's TriggerScript on the object. A
//     level's trigger sectors are LevelGeometry nodes (usually collision only) named like their sector.
//   - A kill zone is a trigger whose script kills: SK3_KillSkater / SK3_KillSkater_Water / ..._Pungee nodename=<a
//     restart> (sk4_scripts.qb: the panel message, then SK3_Killskater_Finish -> KillSkater node=); a teleport's calls
//     TeleportSkaterToNode nodename=<a node> (Obj_MoveToNode); gaps are StartGap GapID= flags=[...] on one trigger and
//     EndGap GapID= score= text= on another (a level's <level>_scripts.qb).
//   - The gap checklist (the pause menu's gap list) is built at the end of cfunc_parse_node_array (0x005A34E0, unless the
//     script integer 0xF7ECD937 is set): the skate module's checklist (0x005656C0 - the career's for the level) Build
//     (0x00578AC0): every EndGap any node's TriggerScript reaches (level_nodes::for_each_node_script_call - every node
//     array, the editor's overlay too) with a score and a text.
//
// What the editor adds:
//   - A trigger volume is a box: a node in the editor's overlay array (level_editor_node_create.h: class GenericNode,
//     type ed_trigger - the Triggers family - with its TriggerScript), centred on the node's pos and turned by its
//     heading, so it moves, turns, drops, undoes and goes Home as other point nodes do (level_editor_node_edit.h); and
//     its collision: a movable box (render::HitMovingBox, its checksum the node's name, every face 0x50) on the movable
//     collision list (render::register_movable) - the trigger component's feeler meets it as it meets a level's trigger
//     faces (no collision cache is current then: the skater's physics sets one only for its own feelers), and a feeler
//     ignoring 0x10 (every other one but the graffiti feelers') never does. A box is hit where a line enters it, so it
//     fires once on the way in.
//   - Its script is made here: compiled .qb tokens (Body) defined through the game's own loader (Scripts::load_qb_data,
//     the file name "editor\thug2_decomp_triggers.qb") as <node>Script - except "Run a script", whose TriggerScript is
//     the script chosen.
//   - Kinds: Kill (SK3_KillSkater, or SK3_KillSkater_Water: the splash) back at a restart; Teleport (TeleportSkaterToNode
//     to a restart / node, an arrow drawn to it); Run a script (one of the level's: those its nodes' TriggerScripts
//     name, or any typed); Gap start / Gap end (made as a pair, one GapID: StartGap with its flags, EndGap with the
//     gap's name and score). After each change the gap checklist is built again as the level's load does (Build: new
//     gaps added) and the editor's gaps no longer there taken out of it (not a level's own gap of the same name).
//   - A level's own trigger volumes are found from their collision (faces with 0x40), their node's TriggerScript walked
//     (level_nodes::for_each_script_call) for the calls above - drawn coloured by kind, an arrow from a teleport to its
//     target. Their collision is switched off / on and (collision only - an invisible wall) moved and turned through
//     level_editor_walls.h (the game's own switch, WorldCell::change_live; their `wall` records) - only when every face of
//     it is a trigger's or it's a wall, so nothing solid goes with it. Or they get an editable copy: an editor trigger
//     with the same TriggerScript over the faces' box (resizable, any kind), the original switched off while the copy
//     is there (its `replaces`).
//   - Saved as layout records (still version 2; older readers skip them):
//       trigger <name> <kind> pos=x,y,z yaw=r size=x,y,z [target=<node>] [water=1] [script=<script>] [gap=<GapID>]
//               [flags=A,B] [score=n] [replaces=<checksum>] [seconds=s] [on=<node>] [text="..."]
//     (a gap end's on=: on that level node's TriggerScript, not a box - Spec::on)
//     (map4: kind `camera` - target= an editor camera, seconds= the shot: LevelEditor_PlayCamera, level_editor_cameras.h)
//     (presets: kind `booster` - strength= its speed, along=1 its direction kept; kind `exit` - a teleport's
//     destination, no box; a teleport's keep=1 - the skater's heading kept)
//     (a level trigger switched off or moved: its `wall` record - level_editor_walls.h)
//   - The level's node array leaving takes everything with it (node_create's listener): the boxes unregistered, the
//     editor's gaps taken out of that level's checklist.
namespace frontend::level_editor::triggers {

constexpr float kDefaultTriggerWidth = 400.0F; // a new trigger box's extents
constexpr float kDefaultTriggerHeight = 200.0F;
constexpr float kDefaultTriggerDepth = 400.0F;
constexpr int kDefaultGapScore = 100;
constexpr int kDefaultBoostStrength = 900; // the jump boost's upward speed
constexpr float kDefaultCameraShotSeconds = 3.0F;
constexpr float kNoRayLimit = 1e30F; // a pick ray with no length limit

// --- the pure parts -----------------------------------------------------------------------------------------------

// (the feature map added Boost and Break after Other: the record words of the older kinds keep their places; the
// presets added Booster - a speed boost - and Exit - a teleport's destination, a node with no box)
enum class Kind : uint8_t { kKill, kJumpTo, kScripts, kGapStart, kGapEnd, kOther, kBoost, kBreak, kViewCam, kSpeed, kExit };
constexpr int kKinds = 11;
const char* kind_name(Kind kind); // "Kill zone"...
const char* kind_word(Kind kind); // the record's: kill, teleport, script, gapstart, gapend, other
bool kind_from_word(const std::string& word, Kind* kind);
uint32_t kind_colour(Kind kind); // ARGB

// What a trigger's script calls (the calls found walking it and the scripts it calls).
struct Calls {
    bool kill = false, water = false, teleport = false, start_gap_ = false, end_gap_ = false;
    uint32_t target = 0;  // a kill's / teleport's nodename=
    uint32_t gap_id_ = 0; // StartGap / EndGap GapID=
    std::string gap_text_;
    int gap_score_ = 0;
    // (the feature map) trigger_jump_boost (its speed= or multi=), Shatter / ShatterAndDie (a breakable), THAW's
    // RailAccelerate (a rail's speed-up: its rate=, else THAW's default 0.05)
    bool boost = false, shatter = false, rail_speed_ = false;
    float boost_speed_ = 0.0F, boost_multi_ = 0.0F, rail_rate_ = 0.0F;
    // (map4) LevelEditor_PlayCamera camera=<node> (level_editor_cameras.h): the camera played
    bool camera = false;
    uint32_t camera_node_ = 0;
};
// The kind a script's calls make it (in this order: kill, teleport, gap end, gap start, a jump boost, a breakable;
// else Script when it has one, Other when it has none).
Kind kind_of_calls(const Calls& calls, bool has_script);

// The gap flags StartGap is given in THUG2's levels (the checkboxes offered).
const std::vector<const char*>& gap_option_labels();

// A trigger volume the editor added (its node's place - pos, heading - is the node's).
struct Spec {
    std::string name; // its node in the overlay ("ed_trigger01")
    Kind kind = Kind::kKill;
    V3 size = {.x = kDefaultTriggerWidth, .y = kDefaultTriggerHeight, .z = kDefaultTriggerDepth}; // the box's extents, centred on the node, turned by its heading
    bool water = false;                 // Kill: SK3_KillSkater_Water (the splash)
    std::string target;                 // Kill: the restart; Teleport: the node it sends the skater to
    std::string script;                 // Script: the script it runs
    std::string gap;                    // kGapStart / kGapEnd: the GapID (the two ends share it)
    std::vector<std::string> flags;     // the gap's flags (StartGap's)
    std::string text;                   // the gap's name (EndGap's text - the gap list's)
    int score = kDefaultGapScore;                    // the gap's score
    uint32_t replaces = 0;              // a level trigger this one stands in for (off while this one is there)
    // Fires on the way out as well (the record's exit=1): the game's trigger component only reports a box where a line
    // enters it (a HitMovingBox is met on the way in), so leaving is seen by Play's inside test on the skater each
    // frame - its TriggerScript run on the skater as the trigger component runs it (0x00434A60).
    bool exit = false;
    // Boost (a jump boost / launch pad - THUG2's own skutils.qb trigger_jump_boost, as THAW's Ruins and BE's fans use
    // it: `trigger_jump_boost speed=<n>` sets the skater's upward velocity to n, its sideways kept): the strength.
    int strength = kDefaultBoostStrength;
    // Break (a breakable - "breaks when hit"): `target` the scenery piece (its sector's name); the box is its box (where
    // it is now, grown a little) and it stands in for its collision (`replaces` - the piece's collision off while it's
    // breakable, so the skater goes through as through THUG2's glass, whose faces are 0x50 too); the script plays
    // `sound` (none: "") and shatters the piece as BO_ShatteringGlass does (Shatter name= area= ... then Kill name=).
    std::string sound;
    // (map4) Camera: `target` an editor camera node (level_editor_cameras.h - Type=ed_camera; any node with
    // targetOffset / positionOffset, or Pos / Angles, will do); the script plays it for `seconds` - LevelEditor_PlayCamera
    // camera=<target> time=<seconds>, the game's own virtual_cam (PlaySkaterCamAnim) - then the skater's camera is back.
    float seconds = kDefaultCameraShotSeconds;
    // (presets) Booster: `strength` the speed (THUG2's skutils.qb trigger_speed_boost, as AP's TRG_TeleDown01 and
    // BA's ride boosts use it). The skater is pushed along the trigger's facing (its +z axis - the arrow drawn):
    // GetSkaterVelocity, then SetSkaterVelocity vel_x / vel_z = the facing times the speed, vel_y=<vel_y> (kept) -
    // or, `along`, keeps going the way it goes at that speed (trigger_speed_boost speed=<n>: SetSkaterVelocity <n>,
    // its direction kept). Both play the game's booster sound (SK6_SFX_Roll_Booster_Sound).
    bool along = false;
    // (presets) Teleport: `keep` keeps the skater's heading and speed (Obj_MoveToNode name=<target> NoReset - without
    // TeleportSkaterToNode's Orient) instead of turning it to the target's facing. Its target may be an Exit: a node of
    // the editor's (kind kExit - no box, no script of its use) placed with it, moved and turned as triggers are.
    bool keep = false;
    // (not saved) The node's heading while its script is made (Sync: a booster pushes along it).
    float facing = 0.0F;
    // A gap end on a level node (the record's on=<node>; "": a box): the gap's StartGap / EndGap put on that node's
    // TriggerScript - a rail point's (run when the skater lands on its segment) or a piece's (run when the skater lips
    // on it), as THUG2's levels hang their rail and lip gaps (BO's TRG_Rail_Wire104Script, BO_BarrierQP85Script) -
    // through the node's editor script (level_editor_node_scripts.h: the node's own script called first). Its node
    // in the overlay marks the place (no box).
    std::string on;
};
// Whether a spec's kind may hang on a level node (the gap ends).
bool can_be_on_node(Kind kind);
// Camera shots kept within these (seconds).
constexpr float kCameraMinSeconds = 0.5F, kCameraMaxSeconds = 60.0F;
float clamp_seconds(float seconds); // (not a number: 3)
// Break's sounds offered (THUG2's shared hits most levels load: Shared\Hits\...; any other may be typed).
const std::vector<const char*>& break_sounds();
// Jump boost strengths kept within these.
constexpr int kBoostMin = 100, kBoostMax = 5000;
bool same_spec(const Spec& a, const Spec& b);
// A name's checksum: "0x" and 8 hex digits are a checksum without a known name, anything else is a name.
uint32_t checksum_of(const std::string& name);
// The name written for a checksum (`known`: its name, if any) - the name, else "0x" and 8 hex digits.
std::string name_for(uint32_t checksum, const char* known);
// The script the editor makes for it and its node's TriggerScript names: "<name>Script" (Run a script: one that
// calls the script chosen - its TriggerScript never changes).
std::string get_script_name(const Spec& spec);
// Why it does nothing yet (null: it works): what it lacks.
const char* get_problem(const Spec& spec);
// A gap's name as the gap list shows it: printable, no quotes or '#' (the layout's comment mark), at most 60 characters.
std::string clean_text(const std::string& text);
// Sizes kept within 10 .. 50000 units.
V3 clamp_size(V3 size);
// The box placed: centred on `pos`, turned by `yaw` (radians about the world's up axis, as a node's heading).
OrientedBox box_of(V3 pos, float yaw, V3 size);
// Whether `p` is inside a placed box (its faces included).
bool get_inside(const OrientedBox& box, V3 point);
// The leaving test, a frame at a time: whether a skater inside last frame (`was`) and not now fires the exit; `known`
// false (the first frame seen - the editor just closed, the trigger just made) never fires.
inline bool get_left(bool known, bool was, bool now) { return known && was && !now; }

// Resize handles: one on the middle of each face of a box - handle 0 / 1 the box's -x / +x face (its own axes), 2 / 3
// -y / +y, 4 / 5 -z / +z. Where a handle is, and its face's outward direction (unit).
V3 handle_point(V3 pos, float yaw, V3 size, int handle);
// A trigger's yaw and one of its handles.
struct HandleOf {
    float yaw{};
    int handle{};
};

V3 handle_direction(HandleOf handle_of);
// A face dragged: its handle and how far along.
struct FaceDrag {
    int handle{};
    float along{};
};

// A face resized: the trigger's new position and size.
struct ResizedFace {
    V3* new_pos_{};
    V3* new_size_{};
};

// A handle dragged `along` units outwards (negative: inwards): the opposite face stays where it is - the size along
// that axis grows by `along` (kept within clamp_size's limits) and the centre moves out by half of what it grew.
void resize_face(V3 pos, float yaw, V3 size, FaceDrag face_drag, ResizedFace resized);

// The compiled script: its statements (each ending with an end of line, 0x01) - e.g. StartGap GapID=x flags=[a, b]:
// 16 <StartGap> 16 <GapID> 07 16 <x> 16 <flags> 07 05 16 <a> 09 16 <b> 06 01. Empty while Problem says why.
std::vector<uint8_t> get_body(const Spec& spec);
// A .qb file (the loader's old format) defining every spec's script ("script <name> ... endscript": 23 16 <name> 01
// <body> 24 01), the checksums' names after them (2B <checksum> <text> 00), then the end (00).
std::vector<uint8_t> qb_file(const std::vector<Spec>& specs);

// A trigger placed (the layout's record: the spec and its node's place).
struct Placed {
    Spec spec;
    V3 pos = {};
    float yaw = 0.0F;
};
// The record's text after "trigger " and back (false: not a record this reads - a bad value, a repeated key, no place).
std::string link_record(const Placed& placed);
bool read_record(const std::string& line, Placed* placed);



// --- proximity nodes (the feature map) ---
//
// A ProximNode (the editor's or a level's) runs ONE script - its TriggerScript, kept by the game in its ProximNode
// (+0xA0, read at nearby_zone_add_node) - both when a skater comes in and when it goes out; the script tells them apart
// with `if Inside` (the level's own: BO's TRG_Proxim_In_LibraryScript). The editor gives a node an enter script and /
// or an exit script: a script of its own, ed_proxim_<node> = `if Inside { <enter> } else { <exit> }`, where a branch
// not chosen calls the node's own script (its arguments passed on - `<script> <...>`), if it has one, so the other half
// keeps working; it is put in the ProximNode's script (+0xA0), the node's structure untouched. Its shape: a sphere
// (Radius: +0x70 / +0x74) or a box - the game's objects::ProximShape::kBox (1: an axis-aligned box in the world, +0x7C - which
// the game otherwise takes from the sector named like the node), here `size` about the node's place plus `offset`
// (kept with the node as it moves). Put back (script, shape, radius, box) as the node had them when the edit goes, in a
// place where the copy doesn't play (layout::copy_play_refused) and with Reset level. Records (version 2; older readers skip them):
//   proxim <node> [enter=<script>] [exit=<script>] [shape=sphere|box] [radius=r] [size=x,y,z] [offset=x,y,z]
struct ProximEdit {
    uint32_t node = 0;
    std::string enter, exit; // the scripts ("": the node's own, if any)
    bool shape = false;      // the shape is the editor's (else as the node has it)
    bool box = false;
    float radius = 0.0F;       // (a sphere's)
    V3 size = {}, offset = {}; // (a box's: its extents and its middle from the node's place)
};
bool same_proxim(const ProximEdit& a, const ProximEdit& b);
// Whether it changes anything (a script or a shape).
bool proxim_edited(const ProximEdit& edit);
std::string proxim_record(const ProximEdit& edit, const char* known); // (after "proxim "; `known`: the node's name)
bool read_proxim_record(const std::string& line, ProximEdit* edit);
// "ed_proxim_" and the node's checksum in 8 hex digits.
std::string proxim_script_name(uint32_t node);
// A proximity trigger's scripts: on enter, on exit and its own.
struct ProximScripts {
    uint32_t enter{};
    uint32_t exit{};
    uint32_t own{};
};

// The body (empty: neither script chosen): 47 <to else> 16 <Inside> 01 [16 <enter> 01 | 16 <own> 2C 01] 48 <to end>
// 01 [16 <exit> 01 | 16 <own> 2C 01] 28 01 - as NeverScript compiles `if Inside {...} else {...}` (the jumps' offsets
// counted from the offset's own first byte).
std::vector<uint8_t> proxim_body(ProximScripts scripts);
struct ProximScript {
    uint32_t node, enter, exit, own;
};
std::vector<uint8_t> proxim_qb_file(const std::vector<ProximScript>& scripts);
// Radius and box sizes kept within these.
constexpr float kProximMin = 10.0F, kProximMax = 20000.0F;

// --- the game side ------------------------------------------------------------------------------------------------

// A level's own trigger volume (its collision's faces with 0x40).
struct LevelTrigger {
    uint32_t sector = 0;   // its sector's checksum (its node's name)
    V3 min = {}, max = {}; // the trigger faces' box
    std::vector<V3> faces; // their corners (3 a face; the first 64 faces)
    int face_count_ = 0;
    bool has_node_ = false;
    uint32_t script = 0; // its node's TriggerScript (0: none)
    Calls calls;
    Kind kind = Kind::kOther;
    bool off = false;  // its collision switched off (by the editor, or while an editable copy stands in for it)
    bool wall = false; // collision only (no geometry): an invisible wall to level_editor_walls.h - movable there
    bool all_trigger_ = false; // every face of its collision a trigger's (switching it off takes nothing else)
    V3 bounds_low_ = {}, bounds_high_ = {}; // (its collision's box when read: moved since - read again)
};
const std::vector<LevelTrigger>& level_triggers();

// The editor's triggers (alive: their node is in the overlay).
struct Added {
    Spec spec;
    bool alive = false;
    V3 pos = {};
    float yaw = 0.0F;
    const char* problem = nullptr;
    Calls calls;         // (Run a script: what the chosen script calls)
    bool broken = false; // (a breakable whose piece is gone - broken in play, hidden: no box until it's back)
};
const std::vector<Added>& added_triggers();
// The other end of a gap: the index in `added` of a live trigger (its node there - a deleted one's spec stays for its
// undo, and is no end) with the same GapID and the other end's kind (-1: none).
int live_partner(const std::vector<Added>& added, int index);
// Whether added_triggers()[index], a gap end, has its other end: a live one of the editor's, or a level trigger whose
// script calls the other end with the same GapID. A gap goes into the level's gap list only so.
bool gap_paired(int index);
// Whether `name` is one of the editor's trigger nodes.
bool is_trigger(uint32_t name);

// The editor starting / stopping; once a frame while it runs (the camera's place and heading: where new triggers go).
void kickoff();
void halt();
void tick(V3 camera, V3 forward, float yaw);
// Every frame, the editor on or off: where the edited copy doesn't play (layout::copy_play_refused - online, another
// copy than a LAN session's own, a career-type mode) the boxes are taken out at once (a second guard: the layout
// doesn't apply there either).
void get_guard();
// T: the volumes shown (and the Triggers window); [editor] triggers= in the ini.
bool get_shown();
void set_shown(bool shown);

// The volumes drawn (their lines in the 3D view - level_editor_gizmo_lines.h - their labels over it) - and the selected editor trigger's resize handles (`selected`: its
// node's name, 0 none; the handle under the cursor or being dragged lit).
void add_overlay(V3 camera, const TickCycle& frame, const Lens& lens, std::span<const uint32_t, 4> viewport, float near_z,
                 std::vector<ui::Overlay::OverlayText>* texts);
void set_selected(uint32_t node);
// The resize handles (drawn by the last add_overlay): the one within `radius` back buffer pixels of (x, y) (-1: none),
// and dragging one - started with the mouse ray, followed each frame (`snap`: sizes on 25s), ended (one undo step).
// The handles' circles go in `circles` (add_overlay's caller passes the overlay's).
void add_handles(std::vector<ui::Overlay::Circle>* circles);
int handle_at(maths::Vec2 at, float radius);
void set_hover_handle(int handle);
bool begin_resize(int handle, V3 origin, V3 dir);
void rescale(V3 origin, V3 dir, bool snap);
void end_resize();
bool resizing();
// Every frame, the editor running or not (`editing`): the skater's leaving of the editor's exit triggers (Spec::exit)
// seen, and their scripts run - in play only (not while editing, not where the copy doesn't play).
void perform(bool editing);
// A click while they're shown: the nearest volume under the ray - an editor trigger's node, or a level trigger's node
// (Nodes::All() index; -1: none, or a level trigger without a node - then it's the one inspected, `sector`).
// Only volumes met before `max_t` along the ray (a plain click: the first occluding surface under the cursor and some
// slack - a volume behind a wall isn't taken; level_editor_picking.h).
bool get_pick(V3 origin, V3 unit_dir, int* node, uint32_t* sector, float max_t = kNoRayLimit);
// The level trigger shown in the Triggers window (0: none) - picked, or chosen in its list.
uint32_t inspected_sector();
void inspect(uint32_t sector);

// A pane's scale and the selected node.
struct PaneState {
    float scale{};
    int selected_node_{};
};

// The UI (level_editor_triggers_ui.cpp, ImGui): the Triggers window (T) and the Inspector's section for a trigger
// node (`node`: Nodes::All() index).
void pane(PaneArea area, PaneState pane_state);
void inspector_section(int index);
// What the UI asks for, done in the next Tick (the UI draws after the editor's update).
void get_queue(std::function<void()> action);
// The UI's actions (queued): a trigger added where the view looks - a kill zone (water: SK3_KillSkater_Water) back at
// the nearest restart, a teleport to the nearest restart, one that runs a script (none chosen yet), a gap (its start
// there, its end 600 units further on) - and selected; one undo step each.
void add_kill(bool water);
void add_teleport();
void append_script();
void register_gap_entry();
// (UX9: the gap wizard) A gap made of two ends placed as given (their specs' size, text, score and the start's flags;
// names and the GapID made fresh) - the start selected; one undo step. Queued like the others.
void add_gap_pair(Placed start, Placed end);
// A trigger's settings changed (`undo`: a step of its own - else begin_edit started one, e.g. a field being dragged).
// A gap's name, score and flags go to both its ends.
void set_spec(const std::string& name, const Spec& spec, bool undo);
void begin_edit();
// A level trigger switched off / on (through level_editor_walls.h - its collision switch, saved as its `wall` record;
// only when its collision is a wall or all trigger faces), selected as an invisible wall (to move / turn it there), or
// given an editable copy (switched off while the copy is there).
void turn_off(uint32_t sector, bool off);
void select_wall(uint32_t sector);
void make_editable(uint32_t sector);
// The other end of a gap selected; a node selected (by name).
void select_partner(const std::string& name);
void select_node_named(uint32_t name);
// A level trigger described ("Kill zone (water) -> TRG_Restart01").
std::string describe_level_trigger(const LevelTrigger& level_trigger);

// Undo: the whole trigger state (the editor's triggers - their specs and nodes - and the level triggers turned off).
struct State {
    std::vector<Spec> specs;
    std::vector<node_create::Spec> nodes;
    std::vector<walls::WallState> walls; // (the level triggers switched here)
    std::vector<ProximEdit> proxims;     // (proximity nodes' scripts / shapes)
};
State store_away();
void get_restore(const State& state);
// A change made since the last call: the state before it (the editor pushes it as one undo step).
bool take_undo(State* before);
// A trigger to select (the one just added; -1: none) - a Nodes::All() index; a level trigger to select as an invisible
// wall (0: none).
int take_select();
uint32_t take_wall_select();

// The layout (level_editor_layout.h): the triggers as they are now, put in place (how many), everything removed.
std::vector<Placed> capture_added();
int get_apply(const std::vector<Placed>& placed, std::string* message);
void reset_all();
// The proximity nodes' edits likewise (put in place after the nodes: how many found).
std::vector<ProximEdit> capture_proxims();
int apply_proxims(const std::vector<ProximEdit>& edits);

// --- the feature map's game side ---
// What a script calls (walked once a level) - the chains' speed-ups read RailAccelerate from it.
Calls script_calls(uint32_t script);
// A jump boost added where the view looks (the Triggers window); one undo step.
void add_boost();
// (map4) A camera trigger added where the view looks, playing the nearest editor camera (level_editor_cameras.h); one
// undo step.
void add_camera();
// --- presets (the Triggers window's one-click setups; each one undo step, the first trigger selected) ---
// A booster where the view looks, facing the way the view looks: a pad on the floor (`area` false: 250 x 60 x 250)
// or a floor area (800 x 120 x 800); speed kDefaultBoosterSpeed.
constexpr int kDefaultBoosterSpeed = 1500;
void add_booster(bool area);
// A teleport where the view looks and its exit 600 units further on (an Exit node, facing the way the view looks),
// the teleport sending the skater there.
void add_teleport_pair();
// An Exit for teleport `name` 600 units in front of it (facing as it faces), the teleport now sending the skater
// there.
void add_exit_for(const std::string& name);
// A two-way gap: two gaps between the same two places (ends 600 units apart along the view) - one each way, named
// "<name>" and "<name> Back", the same flags and score.
void add_two_way_gap();
// Whether `name` is one of the editor's Exit nodes (a teleport destination).
bool is_exit(const std::string& name);
// A scenery piece made breakable (a Break trigger over it, its collision off while it is) or not (the trigger removed,
// its collision back; shown again if a test run broke it); one undo step. The Break trigger standing for it (null:
// none).
void set_breakable(uint32_t sector, bool on);
const Added* breakable_of(uint32_t sector);
// The Inspector's section for one scenery piece (level_editor_triggers_ui.cpp): Breaks when hit, its sound.
void scenery_section(uint32_t sector);
// A proximity node's edit (null: none) and changed (`undo`: a step of its own); its runtime state put in place every
// frame (Guard). Whether the node is a proximity node the game has (its ProximNode).
const ProximEdit* proxim_of(uint32_t node);
void set_proxim(const ProximEdit& edit, bool undo);
bool is_proxim(uint32_t node);
// The selected node has resize handles (an editor trigger, a proximity node).
bool has_handles(uint32_t node);
// The feature map's lines (in the 3D view) and labels, the trigger window shown or not: rail speed-ups' chevrons
// (level_editor_chains.h), the selected / edited proximity nodes' shapes, breakables' cracks, boosts' arrows.
void add_extras(V3 camera, const TickCycle& frame, const Lens& lens, std::span<const uint32_t, 4> viewport, ExtrasPick extras_pick, std::vector<ui::Overlay::OverlayText>* texts);

// For the Inspector, the help and the screenshot sidecar: a line about the triggers.
std::string describe();

// The career save (game/skate/edited_copy_career.h, through the editor's extension): the names of the gaps the editor
// put in `checklist` (false, nothing: it isn't the checklist they went into, or there are none) and the level's own gap
// names (a level gap of the same name is the level's, not the editor's).
bool get_editor_gaps(const goals::GapTally* checklist, std::vector<std::string>* names,
                     std::vector<std::string>* level_names);

} // namespace frontend::level_editor::triggers
