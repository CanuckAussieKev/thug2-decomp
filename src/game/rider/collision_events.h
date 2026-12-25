#pragma once

// NOT ORIGINAL - [debug] collision_events (thug2-decomp.ini, default 0): logs each time the skater's velocity turns
// round (reverses) on the ground, with what caused it - to find the spots in converted levels where the collision is
// wrong (no ground, an invisible wall or ramp, a face flagged unskatable...) by skating round and reading the log
// afterwards (tools/game/collision_events.ts groups them). Our own debugging aid, not in the original game.
//
// How it works:
// - The skater's physics paths that turn, reflect or stop the skater against collision call note_path after they ran
//   (core_physics_walls.cpp, core_collision.cpp, core_physics.cpp): which path, the face the component's feeler hit
//   and the feeler's line. Nothing is changed; with the switch off note_path returns at once.
// - end_frame (the end of SkaterPhysicsModule::tick_frame, once a frame) keeps the last 90 frames (find_reversal). A
//   reversal: on the ground now, moving (5+ inches a second); within the last 60 frames a ground frame moving 60+
//   along a direction at least 145 degrees from today's (dot < -0.8); and between them a sudden change - one frame's
//   direction turning by more than 60 degrees or the speed going through zero (a turn, even a sharp one, is a few
//   degrees a frame and isn't one). Not counted when the skater was on a rail / lip / wall in between or in the air
//   for more than 20 frames (a quarter pipe's air).
// - Checkpoints through the frame's physics (Checkpoint: core_update.cpp, core_ground.cpp, check_for_ground) keep the
//   velocity at each and the feeler's line; the event says between which two it turned round
//   (flipped=<before>><after>@<frame>).
// - The event's reason (choose_reason):
//   - "uber-frig": the velocity exactly negated between one frame's physics and the next (flipped=update-rest>
//     update-start): the skater's adjust-physics component (SkaterAdjustPhysics, 0x004F8420 - not rewritten) found
//     NO collision within uber_frig_current_height feet under the skater and put it back where the frame began (the
//     core's +0x98), velocity negated - a hole in the level's collision just ahead (the probes show where). Its face
//     is the last ground the skater stood on, its ray the frig's own down feeler;
//   - else the strongest path that ran between the two frames (Path below);
//   - none: "slope" - the ground's own gravity turned the skater back - only when the ground was steeper than 5
//     degrees somewhere in the window; on flatter ground it's the player turning round (braking, pushing back,
//     reverting) and nothing is logged.
// - Three probe lines (each twice: as the skater's feelers see the world - faces flagged 0x10 skipped - and seeing
//   every face): down through the face's hit point, down 24 inches beyond it, and ahead from the old position at the
//   forward feeler's height - beyond and ahead along the travel direction BEFORE the reversal (probe_dir), i.e. where
//   the skater was going, not where he goes after it.
// - The main line, "collision-event: key=value ..." (format_event), and a second, "collision-event-detail: n=<the
//   same> ..." (format_detail): the skater's state and input, the deciding ray, the face's corners and object and its
//   nearest edge (open: no face of its object across it and nothing under a probe just beyond it - a dropped piece),
//   the level's collision / scene files (size and time, to tell a reconverted file), the approach, the camera.
// - Rate limit: the same spot (within 40 inches) again within 1 second isn't logged; the next line there says how
//   many were left out (repeats=).
// - On screen: "collision event <n>: <reason>" for 2 s (ext::show_notice - the screenshot key's; " (screenshot)" when
//   one was taken). A level's first frame logs "collision-event: logging on in <level>".
// - [debug] collision_event_screenshots (default 1 - 0 turns them off): a screenshot of the event's frame
//   (ext::request_event_shot - the screenshot key's; the reversal is seen the frame it happens, while the camera
//   still looks the way the skater was going - it follows his turn only over the next frames), named in the log.

#include <cstdint>
#include <span>
#include <string>
#include <array>

#include "base/maths/vec4.h"

namespace skater {
class SkaterPhysicsModule;
} // namespace skater

namespace skater::collision_events {
constexpr std::size_t kProbeFaceCount = 6;
constexpr int kProbeFaceLimit = 6; // the same, as an int count (the loops)

// Which physics path ran (the order is the priority when several ran: the first wins).
enum class RouteWay : uint8_t {
    kWallAheadCorner,  // 0x005059D0's second feeler: into a corner - turned back by pi less the bounce, halved
    kWallAhead,        // 0x00506E50 -> 0x005059D0: the forward feeler hit a wall / unskatable face - bounced off it
    kWallAheadPlant,   // 0x005059D0 left to 0x004FF670 (the wall push-off) instead
    kSideWall,         // 0x0050A2C0 on the ground: a near-vertical wall to the side - put back, turned off it
    kAirBonk,          // 0x00508780: a wall ahead in the air - the velocity along it, pushed off
    kAirWallVert,      // 0x00508780 on vert: back at the hit, the velocity along the wall
    kCeiling,          // 0x00504EE0 / 0x005051B0: kept under a ceiling, the velocity along it
    kGroundUnskatable, // 0x00509BD0: the ground feeler hit a face that isn't skatable - off the ground
    kGroundRejected,   // 0x00509BD0: ground too steep against the last or too far below - off the ground
    kNoGround,         // 0x00509BD0: nothing under the skater - off the ground
    kWallAheadClimb,   // 0x00506E50: the forward feeler hit skatable ground at an angle - moved onto it
    kTotalOf,
};
const char* path_name(RouteWay path);

// [debug] collision_events (read once).
bool get_on();

// After a path ran: `component` the skater's core physics component (its feeler's hit and line are read), `before`
// the skater's velocity when the path began.
void note_path(SkaterPhysicsModule* component, RouteWay path, const maths::Vec4& before);

// The end of the core physics component's update.
void end_frame(SkaterPhysicsModule* component);

// A point in the frame's physics (label: a name without spaces): the velocity there is kept, and an event says
// between which two the velocity turned round (flipped=<before>><after>).
void checkpoint(SkaterPhysicsModule* component, const char* label);

// (round TWIN9) The newest frame's checkpoints as "label:<speed>" pairs, space-joined - the speed the horizontal
// length (x, z) of the velocity there, as the speed cap measures it; empty when the switch is off or no mark is kept.
// The twin's K line carries it (devtools/twin.cpp) to find which step of a frame changed (or kept) the speed.
std::string frame_marks_text();

// (round TWIN12) A note of this frame's ground check (text: ";key:value" fields, floats as their bits), carried on
// frame_marks_text's " gc=" fields - the twin compares them with THUG1's ground check 0x00568C80.
void note_ground_check(SkaterPhysicsModule* component, const std::string& text);
// (round TWIN14) Any of the ground step's notes in the frame's order: " <key>=<text>" (wa= the wall-ahead check's
// position before and after, its feeler and hit - THUG1's wrapper of 0x005640D0 writes the same fields).
void note_step_field(SkaterPhysicsModule* component, const char* key, const std::string& text);
// (round TWIN15) A step note of the velocity's bits: " vb=<label>:<x>,<y>,<z>" (THUG1's recorder writes the same at the
// same points - tools/physrec/recorder/twin_thug1.cpp note_velocity).
void note_velocity(SkaterPhysicsModule* component, const char* label);
// (round TWINTH13) A step note of the skater's matrix and velocity after a labelled step: " mx=<label>:<row 0>/<row 1>/
// <row 2>;<label>_v:<velocity>" (the THPS sides' recorder writes the same after the same steps - twin_thps.cpp t3_note_rows).
void note_rows(SkaterPhysicsModule* component, const char* label);
// note_rows as the scope ends - after a step, whichever way it returns.
class RowsNoteAtExit {
public:
    RowsNoteAtExit(SkaterPhysicsModule* component, const char* label) : component_(component), label_(label) {}
    ~RowsNoteAtExit() { note_rows(component_, label_); }
    RowsNoteAtExit(const RowsNoteAtExit&) = delete;
    RowsNoteAtExit& operator=(const RowsNoteAtExit&) = delete;
    RowsNoteAtExit(RowsNoteAtExit&&) = delete;
    RowsNoteAtExit& operator=(RowsNoteAtExit&&) = delete;

private:
    SkaterPhysicsModule* component_;
    const char* label_;
};
// The bits of x, y and z, comma-joined (for note_ground_check).
std::string bits_text(const maths::Vec4& v);
std::string bits_text(float value);
// (round TWIN13) A note of what follow_vert_wall's feeler found (kept only while the switch is on): the try that
// found it (`stage`), the face (its sector / object, index, flags, normal, hit point), the feeler's line, the dot of
// its normal with the wall's (x, z) and whether the skater stayed on it; and the notes since the last take,
// space-joined (the twin's K line, vw=).
void note_vert_wall(const SkaterPhysicsModule* component, const char* stage, double dot, bool kept);
std::string take_vert_wall_notes();

// --- the decisions (pure) ----------------

// A frame as the detector sees it.
struct Motion {
    uint32_t frame = 0;
    int state = 0; // the SkaterState state: 0 ground, 1 air, 2 wall ride, 3 lip, 4 rail, 5 wallplant
    std::array<float, 3> vel = {};
};
// The reversal's earlier frame (an index into `frames`, oldest first, the newest last), or -1 for none.
int find_reversal(std::span<const Motion> frames);
// The ground counts as a slope below this normal y (cos 5 degrees).
constexpr float kSlopeNormalY = 0.9962F;
// The reason, or null when the event isn't logged (no path, the ground never steeper than 5 degrees: the player
// turned round). `path`: the strongest path's name (null: none).
const char* choose_reason(bool uber_frig, const char* path, float ground_min_y);

// --- the lines' text (pure) ----------------

struct Face {
    bool hit = false;
    bool object = false;   // a movable object's collision (else level geometry)
    uint32_t checksum = 0; // the collision object's (the sector's) / the object's id
    int index = -1;
    uint16_t flags = 0;
    uint8_t terrain = 0;
    std::array<float, 3> point = {};
    std::array<float, 3> normal = {};
    void* coll_obj_ = nullptr;       // (not printed: the render::HitMesh hit, for its geometry)
};

struct Occurrence {
    int number = 0;
    std::string level;
    uint32_t frame = 0;
    const char* reason = "";
    std::string paths;  // the paths that ran, comma-separated ("-": none)
    std::array<float, 3> spot = {}; // where to look: the face's hit point, or the skater
    std::array<float, 3> pos_before_ = {};
    std::array<float, 3> pos = {};
    std::array<float, 3> vel_before_ = {};
    std::array<float, 3> vel_after_ = {};
    float heading_before_ = 0, heading = 0;
    std::array<float, 3> ground_normal_ = {};
    float ground_min_y_ = 1; // the ground normal's lowest y between the two frames
    int frames = 0;          // frames between the two
    Face face;
    std::array<Face, kProbeFaceCount> probes;           // down at the hit, down beyond, ahead - each as the skater sees, then every face
    std::array<float, 3> probe_dir_ = {}; // the direction of the beyond / ahead probes: the travel before the reversal
    std::string flipped;      // the checkpoints the velocity turned round between ("-": not seen)
    int repeats = 0;          // events left out at this spot since the last line (the rate limit)
    std::string screenshot;   // "-", "requested" or "busy"
};

struct Detail {
    int number = 0;
    const char* state = "-";   // ground / air / wallride / lip / rail / wallplant
    const char* physics = "-"; // skating / walking
    float speed = 0;
    bool trick = false;
    const char* balance = "-";       // manual / nose_manual / skitch
    std::string input = "-";         // the buttons held at the event ('+'-joined)
    std::string input_window_ = "-"; // ... at any frame of the window
    std::array<float, 2> stick = {};
    bool ray = false; // the feeler that decided it
    std::array<float, 3> probe_origin_ = {};
    std::array<float, 3> ray_end_ = {};
    bool geometry = false; // the face's corners and object
    std::array<std::array<float, 3>, 3> corners = {};
    std::array<float, 3> bounds_low_ = {};
    std::array<float, 3> bounds_high_ = {};
    int edge = -1; // the face's edge nearest the spot (corner k to k+1)
    float edge_distance_ = 0;
    int edge_open_ = -1;                          // 1 open, 0 a face across it, -1 not known
    std::string col_file_ = "-", scn_file_ = "-"; // "<size>@<time>"
    std::string approach = "-";                   // positions over the last second: "x,y,z,<state letter>;..."
    bool camera = false;
    std::array<float, 3> camera_pos_ = {};
    std::array<float, 3> camera_dir_ = {};
};

// --- rail pass-through (rail_pass_events.cpp) ----------------
//
// [debug] rail_pass_events (default 1; only with collision_events on): logs a "rail-pass:" line (and a
// "rail-pass-detail:" one) each time the skater's path between two frames goes THROUGH a rail - not over it, not
// along it on a grind - and shows "Through a rail: <node>" for 2 s (a picture too, unless collision_event_screenshots
// is 0). Two kinds:
// - "node": the move (last frame's position to this one's), seen from above, crosses a rail node's segment (the
//   level's rails, from the skate module's rail manager), and at the crossing the rail is between kRailBoardClear and
//   kRailBodyReach over the skater's position - he went through it at board or body height. Only while he's upright
//   (his up at least 0.7 along the world's: on a ramp's vert face the coping's rail is crossed from below by design).
//   Not counted while he's on a rail or a lip (either frame) or after a teleport.
// - "mesh": no rail node crossed, but the move at the forward feeler's height (Skater_First_Forward_Collision_Height
//   up the skater's up), cast backwards from the new position to the old one, meets a face that is a wall to him (its
//   normal less than 0.5 along his up) from its front - the skater came through that face from behind. The game's line tests are one-sided (render::ray_hits_triangle - only a
//   line coming from the side a face's normal points to hits it), so a one-sided face lets him through one way.
//   Counted only for faces a rail's collision would be: flagged 0x1000 (FaceFlag::kNoParkEdit - rails' curtains carry
//   it: a grind isn't knocked off by it) or within 24 inches of a rail segment (seen from above; its height within
//   kRailBodyReach of the hit).
// What the lines say: the rail (node, its next, the segment, active or not), the rise (how far the rail was above the
// skater), the skater's state, speed, balance, last trick, both positions and the velocity, the last try_grind's
// outcome (note_grind: "not-in-air" - grinds only start from the air, "grind-button-up", "no-rail-in-reach",
// "rail-refused", "started"... and how many frames before), and three probes across the rail at the crossing, at the
// feeler's height over the skater: "as_skater" from the side he came from, as his feelers see (faces flagged 0x10
// skipped; one-sided), "from_far_side" the other way, and "all_faces" from his side seeing every face - so a rail with
// collision on one side only (from_far_side hits, as_skater doesn't), with no collision (none hit) or with
// non-collidable collision (only all_faces hits) tells itself apart. The same spot again within a second isn't
// logged (repeats= on the next line there).

constexpr float kRailBoardClear = 2.0F;  // a rail at most this far over the skater's position is ridden over
constexpr float kRailBodyReach = 72.0F;  // ... and at least this far over him is over his head

// [debug] rail_pass_events, with collision_events on.
bool rail_pass_on();

// try_grind's outcome (a word without spaces), kept with the frame for the rail events.
void note_grind(SkaterPhysicsModule* component, const char* outcome);

// Where a move from p0 to p1 crosses the rail a-b, seen from above (x, z): the fractions along each and how far the
// rail is over the move there (rise).
struct RailCrossing {
    bool crossed = false;
    float path_at = 0;
    float rail_at = 0;
    float rise = 0;
};
RailCrossing cross_rail(const std::array<float, 3>& p0, const std::array<float, 3>& p1, const std::array<float, 3>& a,
                        const std::array<float, 3>& b);
// Whether a crossing went through the rail (the rise between kRailBoardClear and kRailBodyReach).
bool through_rail(const RailCrossing& crossing);

// A frame as the rail check takes it.
struct RailFrame {
    uint32_t frame = 0;
    int state = 0;   // SkaterState (0 ground, 1 air, 2 wallride, 3 lip, 4 rail, 5 wallplant)
    int physics = 0; // 0 skating, 1 walking
    bool trick = false;
    uint32_t balance = 0;
    std::array<float, 3> pos = {};
    std::array<float, 3> vel = {};
};
// Once a frame (end_frame): the move from `before` to `now`.
void check_rail_pass(SkaterPhysicsModule* component, const RailFrame& before, const RailFrame& now);

// (shared by collision_events.cpp and rail_pass_events.cpp)
Face probe_face(const std::array<float, 3>& from, const std::array<float, 3>& to, bool everything);
std::string checksum_name(uint32_t checksum);
std::string loaded_level_name();
bool quiet_spot_again(const std::array<float, 3>& at, int* repeats);
const char* skater_state_name(int state);
const char* balance_kind_name(uint32_t kind);

// The face flags' names, '|'-joined ("0" for none).
std::string flag_names(uint16_t flags);
// A face as one value: "none" or "sector:<name>;face:<i>;flags:0x<f>;decoded:<names>;terrain:<t>;n:<x,y,z>;at:<x,y,z>"
// ("object:<name>" for a movable's). `name` names a checksum (no spaces).
std::string face_text(const Face& face, std::string (*name)(uint32_t));
// The main line, starting "collision-event: ".
std::string format_event(const Occurrence& event, std::string (*name)(uint32_t));
// The second line, starting "collision-event-detail: n=<n> ".
std::string format_detail(const Detail& detail);
// The pad's buttons held in `mask` (bit i: the PadSnapshot's i-th button), '+'-joined ("-" for none).
std::string pad_button_labels(uint16_t mask);

} // namespace skater::collision_events
