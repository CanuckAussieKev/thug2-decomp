// The Walk component's update and moves (GameObjects::FootMovement, 0x00529F80-0x0052D6A0): see walk_physics.h. From the
// disassembly: the x87 arithmetic is followed where it keeps values unrounded (doubles here) and where it stores
// them (floats).

#include "base/maths/x87.h"
#include "base/core/layout_32bit.h"
#include "game/rider/physics_observer.h"
#include "game/rider/walk_physics.h"
#include "game/rider/jump_log.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <gsl/pointers>
#include <array>

#include "base/core/enum_ops.h"
#include "base/core/dbg.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "base/maths/shape_tests.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "game/online/gamenet_manager.h"
#include "engine/render/coll_cache.h"
#include "engine/objects/movable_contact.h"
#include "engine/render/coll_line.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/control_pad.h"
#include "engine/objects/entity.h"
#include "engine/objects/walk_lerp.h"
#include "engine/objects/ride_tracker.h"
#include "engine/objects/smtptr.h"
#include "engine/script/param_struct.h"
#include "engine/sys/game_clock.h"
#include "engine/sys/stopwatch.h"
#include "game/rider/career_physics.h"
#include "game/rider/controls.h"
#include "engine/objects/trigger_component.h"
#include "game/rider/core_physics.h"
#include "game/rider/skater_state.h"
#include "game/rider/walk_camera.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/camera_lookaround.h"
#include "engine/objects/node_components.h"
#include "game/rider/vehicle_sound.h"
#include "engine/objects/trigger_events.h"
#include "game/rider/physics_control.h"
#include "engine/objects/input_component.h"
#include "game/rider/tagging.h"
#include "base/core/checked_index.h"
#include "game/online/net_game_state.h"
#include "engine/render/coll_obj.h"

namespace objects {

namespace {
constexpr maths::X87 kLadderSignTolerance = 0.10000000149011612; // 0.1f as a double
constexpr int kStateTimeoutMs = 500;
constexpr int kReportInsideMovingGround = 0x369;  // report ids of the walking state's "within moving object" checks
constexpr int kReportInsideMovingAir = 0x74B;
constexpr maths::X87 kHalf = 0.5;
constexpr int kLedgeTries = 8;
constexpr maths::X87 kJumpSpeedFactor = 2.0;           // v = sqrt(2 g h)
constexpr int kFloorContact = 7;
constexpr int kBarrierSideContact = 6;
constexpr uint32_t kWalk = 0x726E85AA; // Walk

// The component's fields (offsets).

// Animation states.
constexpr uint32_t kAnimWait = 0x4FE6069C;       // ANIMWAIT
constexpr uint32_t kHangMoveRight = 0x279B1F0B;  // HangMoveRight
constexpr uint32_t kHangMoveLeft = 0x2D9815C3;   // HangMoveLeft
constexpr uint32_t kHang = 0x4194ECCA;           // HANG
constexpr uint32_t kLadderMoveUp = 0xAF5ABC82;   // LadderMoveUp
constexpr uint32_t kLadder = 0xC84243DA;         // Ladder
constexpr uint32_t kLadderMoveDown = 0xFEC9DDED; // LadderMoveDown
constexpr uint32_t kSkid = 0x1D537EFF;           // Skid
constexpr uint32_t kStand = 0x9B46E749;          // Stand
constexpr uint32_t kLand = 0x57FF2A27;           // Land
constexpr uint32_t kWalkOffEdge = 0xABF1F6AC;    // WalkOffEdge

// Names.
constexpr uint32_t kWalkParameters = 0x6775E538;        // walk_parameters
constexpr uint32_t kHangMoveAnimSpeed = 0x1A47FFAB;     // hang_move_animation_speed
constexpr uint32_t kLadderMoveSpeed = 0x0AB2DB54;       // ladder_move_speed
constexpr uint32_t kSpeedName = 0xF0D90109;             // speed
constexpr uint32_t kSetAnimSpeed = 0xBD4EDD44;          // (the animation component's member function given the speed)
constexpr uint32_t kAir = 0x439F4704;                   // AIR (an event; also the air's animation state)
constexpr uint32_t kPeggedDurationForSkid = 0x8E1CF27A; // pegged_duration_for_skid
constexpr uint32_t kCurbFloatLerpDownRate = 0x9B3388FA; // curb_float_lerp_down_rate
constexpr uint32_t kRehangDelay = 0xE6E0C0A4;           // rehang_delay (a skater physics value)
constexpr uint32_t kStickyLandThresholdSpeed = 0x530DCF34; // sticky_land_threshold_speed (the same)
constexpr uint32_t kSnapUpHeight = 0xCEE3A3E1;             // snap_up_height
constexpr uint32_t kSnapDownHeight = 0xAF3E4251;           // snap_down_height
constexpr uint32_t kMaxUnnoticedGroundSnap = 0xD3193D8E;   // max_unnoticed_ground_snap
constexpr uint32_t kInitialVertVelBoost = 0x17B37748;      // initial_vert_vel_boost
constexpr uint32_t kSteppedUp = 0x93FCF3ED;                // (events for a big step up / down; names not recovered)
constexpr uint32_t kSteppedDown = 0x56E21153;
constexpr uint32_t kSkaterOffEdge = 0xD96F01F1;             // SkaterOffEdge (an event)
constexpr uint32_t kHoldTimeForMaxJump = 0x12333EBD;        // hold_time_for_max_jump
constexpr uint32_t kMinJumpFactor = 0x246D0BF3;             // min_jump_factor
constexpr uint32_t kHangJumpFactor = 0xF2FA5845;            // hang_jump_factor
constexpr uint32_t kJumpVelocity = 0x63D62A21;              // jump_velocity
constexpr uint32_t kJumpHorizSpeed = 0x839FE542;            // jump_horiz_speed (a skater physics value)
constexpr uint32_t kBarrierJumpHighestBarrier = 0xDA85F5AE; // barrier_jump_highest_barrier
constexpr uint32_t kBarrierJumpMaxAngle = 0x78E6A5EC;       // barrier_jump_max_angle
constexpr uint32_t kBarrierJumpMinClearance = 0x72660978;   // barrier_jump_min_clearance
constexpr uint32_t kBarrierJumpDelay = 0x38D36700;          // barrier_jump_delay
constexpr uint32_t kFeelerLength = 0x99978D2B;              // feeler_length
constexpr uint32_t kProbeElevation = 0x6DA7F696;            // feeler_height
constexpr uint32_t kPushFeelerLength = 0xA20C43B7;          // push_feeler_length
constexpr uint32_t kPushStrength = 0x4D16F37D;              // push_strength
constexpr uint32_t kMinAnimRunSpeed = 0x0BD6A05D;           // min_anim_run_speed
constexpr uint32_t kSkaterJump = 0x8687163A;                // SkaterJump (an event)
constexpr uint32_t kJump = 0x584CF9E9;                      // Jump (the animation state)
constexpr uint32_t kJumpRequested = 0x6B9CA247;             // JumpRequested (an event handler type)

constexpr float kWallGap = 0.1F;                            // 0x00645D74
constexpr float kSlideGap = 0.05F;                          // 0x00645D6C
constexpr float kBigStepDown = -3.0F;                       // 0x0064C798
constexpr float kNudge = 0.001F;                            // 0x006461D8
constexpr maths::X87 kMinHeadingLength = 0.0010000000474974513; // (0.001f)
constexpr maths::X87 kSeventhTurn = 0.8975979089736938;         // 0x00646968 (2 pi / 7, as a float)
constexpr maths::X87 kDegrees = 0.01745329238474369;            // 0x00645464 (pi / 180, as a float)
constexpr maths::X87 kNinth = 0.1111111119389534;               // 0x0064C79C (1 / 9, as a float)
constexpr maths::X87 kSteepGround = 0.5;                        // 0x006453BC
constexpr maths::X87 kFloorBelow = 0.7070000171661377;          // 0x006467BC
constexpr maths::X87 kMovingSqr = 0.009999999776482582;         // 0x0064544C (0.01f)
constexpr maths::X87 kStillLength = 0.0001;                     // 0x006484A0
constexpr maths::X87 kStillSqr = 1e-08;                         // 0x0064C7A0
constexpr maths::X87 kMostlyStopped = 0.25;                     // 0x006467AC

constexpr float kCameraRate = 0.05F;            // 0x3D4CCCCD
constexpr maths::X87 kHangTurn = 0.949999988079071; // 0x0064C790 (radians)
constexpr float kHangTurnBack = -0.95F;         // 0xBF733333

// (round T1WALK) THUG.exe 0x00467270's turn upright (kWalkRotateUprightOnDismount).
constexpr uint32_t kRotateUprightDuration = 0xB0675803; // rotate_upright_duration
constexpr float kNearlyUpright = 0.999F;                // 0x006305C8 (a double of the float)
constexpr float kHalfTurn = 3.14159274F;                // 0x0063071C
constexpr double kUpsideDownLift = 6.0;                 // 0x0062FA28

// walk_parameters' float `name` (asserted).
float walk_parameter(uint32_t name)
{
    float value = 0.0F;
    script::read_sub_struct(kWalkParameters)->fetch_float(name, &value, 1);
    return value;
}

// The game clock as the skater code reads it (0x0044ECE0 plus the offset at 0x00696D60).
int get_now() { return frame_clock::game_clock_elapsed() + clock_offset(); }

// The walk halted (the trigger component's +0x26: what it does this frame is over).
bool halted(const FootMovement* walk) { return static_cast<bool>(walk->physics_control()->flag26()); }

// Nx's current collision cache (0x00691974), cleared after each state's update.
void clear_current_cache() { render::set_current_cache(nullptr); }

// The ride component's moving object containing the segment from `from` to `to` (0x00427B30), or null.
GameEntity* moving_object_around(void* /*ride*/, maths::Vec4* to, maths::Vec4* from)
{
    return objects::MovingSurfaceModule::find_contact_ahead(to, from);
}

// The debug line the original prints when it finds itself inside a moving object.
void report_inside(int line, const char* where)
{
    debug::printf("M:%s:%i: %s\n", "mponents\\WalkComponent.cpp", line, where);
}

// A local feeler going away: the object hit let go of (the original's inlined smart pointer destructor; cleared, so
// the feeler's own destructor has nothing left to do).
void release_hit(render::ProbeRay* feeler) { feeler->entity().get_release(); }

// `position` put `gap` off the feeler's hit along its normal (x, y and z's offsets rounded first, w's not).
void put_off(maths::Vec4* position, const render::ProbeRay* feeler, float gap)
{
    const maths::Vec4& point = feeler->contact_pos();
    const maths::Vec4& normal = feeler->surface_dir();
    const maths::X87 scale = gap;
    position->x = point.x + static_cast<float>(normal.x * scale);
    position->y = point.y + static_cast<float>(normal.y * scale);
    position->z = point.z + static_cast<float>(normal.z * scale);
    position->w = static_cast<float>((normal.w * scale) + point.w);
}

// The skater component's state flags (its +0x1528).

// One of the eight contacts (+0xA0, 0xCC each): what feeler 0-6 (around it, a seventh of a turn apart from the facing)
// or 7 (along the fall) found.
using Contact = WalkContact;
Contact& contact_at(FootMovement* walk, int index) { return core::at(walk->get_contacts(), index); }
const Contact& contact_at(const FootMovement* walk, int index) { return core::at(walk->get_contacts(), index); }

// Where it hangs along the hang's facing (+0x18B4): (the position plus the ride check's offset) . that facing.
float hang_plane(const FootMovement* walk)
{
    const maths::Vec4& position = walk->pos();
    const maths::Vec4& offset = walk->critical_point_offset();
    const maths::Vec4& facing = walk->push_normal();
    const maths::X87 x = maths::X87(position.x) + offset.x;
    const maths::X87 y = maths::X87(position.y) + offset.y;
    const maths::X87 z = maths::X87(position.z) + offset.z;
    return static_cast<float>(((z * facing.z) + (y * facing.y)) + (x * facing.x));
}

// Stopped by what it walks into: no velocity, the run animation's speed down to min_anim_run_speed, blocked.
void halt(FootMovement* walk)
{
    walk->vel() = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    const float minimum = walk_parameter(kMinAnimRunSpeed);
    float& speed = walk->get_speed();
    speed = minimum < speed ? minimum : speed;
    walk->set_blocked(true);
}

// a + b in the x87's double precision, stored as a float.
float append_one(float a, float b) { return static_cast<float>(maths::X87(a) + b); }

// The walk camera's override (0x00525F70: change_forced_heading - the walk camera component, not rewritten here).
void set_camera_override(void* camera, const maths::Vec4* facing, float rate)
{
    static_cast<FootView*>(camera)->change_forced_heading(facing, rate);
}

} // namespace

// 0x0052A5C0
gsl::owner<ObjectModule*> FootMovement::fabricate() { return new FootMovement; }

// 0x0052A190
FootMovement::FootMovement()
{
    // (the contacts, the cache and the feeler made first by their constructors)
    set_kind_tag(kWalk); // Walk
    control_.heading = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    jump_.velocity = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
}

// The original's layout: every field at its offset, then the component's size (the pool and the heaps report).
void FootMovement::check_layout()
{
    struct FieldAt {
        std::size_t now;
        std::size_t original;
    };
    constexpr std::array kLayout{
        FieldAt{.now = offsetof(FootMovement, phase_.state), .original = 0x18},
        FieldAt{.now = offsetof(FootMovement, phase_.changed_at), .original = 0x1C},
        FieldAt{.now = offsetof(FootMovement, phase_.previous), .original = 0x20},
        FieldAt{.now = offsetof(FootMovement, pos_), .original = 0x24},
        FieldAt{.now = offsetof(FootMovement, vel_), .original = 0x34},
        FieldAt{.now = offsetof(FootMovement, up_speed_), .original = 0x44},
        FieldAt{.now = offsetof(FootMovement, facing_), .original = 0x48},
        FieldAt{.now = offsetof(FootMovement, up_), .original = 0x58},
        FieldAt{.now = offsetof(FootMovement, old_pos_), .original = 0x68},
        FieldAt{.now = offsetof(FootMovement, frame_.anim), .original = 0x78},
        FieldAt{.now = offsetof(FootMovement, frame_.previous_anim), .original = 0x7C},
        FieldAt{.now = offsetof(FootMovement, frame_.length), .original = 0x80},
        FieldAt{.now = offsetof(FootMovement, control_.heading), .original = 0x84},
        FieldAt{.now = offsetof(FootMovement, control_.deflection), .original = 0x94},
        FieldAt{.now = offsetof(FootMovement, control_full_), .original = 0x98},
        FieldAt{.now = offsetof(FootMovement, stick_steers_), .original = 0x99},
        FieldAt{.now = offsetof(FootMovement, jump_held_), .original = 0x9A},
        FieldAt{.now = offsetof(FootMovement, off_vert_), .original = 0x9B},
        FieldAt{.now = offsetof(FootMovement, model_lift_), .original = 0x9C},
        FieldAt{.now = offsetof(FootMovement, contacts_), .original = 0xA0},
        FieldAt{.now = offsetof(FootMovement, anim_speed_scaling_), .original = 0x700},
        FieldAt{.now = offsetof(FootMovement, speed_), .original = 0x704},
        FieldAt{.now = offsetof(FootMovement, last_speed_), .original = 0x708},
        FieldAt{.now = offsetof(FootMovement, locked_to_heading_), .original = 0x70C},
        FieldAt{.now = offsetof(FootMovement, pad70d_), .original = 0x70D},
        FieldAt{.now = offsetof(FootMovement, unknown710_), .original = 0x710},
        FieldAt{.now = offsetof(FootMovement, curb_.offset), .original = 0x714},
        FieldAt{.now = offsetof(FootMovement, curb_.floating), .original = 0x718},
        FieldAt{.now = offsetof(FootMovement, curb_.pad5), .original = 0x719},
        FieldAt{.now = offsetof(FootMovement, critical_point_offset_), .original = 0x71C},
        FieldAt{.now = offsetof(FootMovement, upright_.time), .original = 0x72C},
        FieldAt{.now = offsetof(FootMovement, upright_.angle), .original = 0x730},
        FieldAt{.now = offsetof(FootMovement, upright_.axis), .original = 0x734},
        FieldAt{.now = offsetof(FootMovement, facing_y_), .original = 0x744},
        FieldAt{.now = offsetof(FootMovement, leaving_.to), .original = 0x748},
        FieldAt{.now = offsetof(FootMovement, leaving_.grind_point), .original = 0x74C},
        FieldAt{.now = offsetof(FootMovement, leaving_.grind_rails), .original = 0x75C},
        FieldAt{.now = offsetof(FootMovement, leaving_.grind_node), .original = 0x760},
        FieldAt{.now = offsetof(FootMovement, leaving_.grind_object), .original = 0x764},
        FieldAt{.now = offsetof(FootMovement, leaving_.acid_drop), .original = 0x768},
        FieldAt{.now = offsetof(FootMovement, hit_cache_), .original = 0x790},
        FieldAt{.now = offsetof(FootMovement, camera_), .original = 0x175C},
        FieldAt{.now = offsetof(FootMovement, walk_camera_), .original = 0x1760},
        FieldAt{.now = offsetof(FootMovement, hang_rail_.node), .original = 0x1764},
        FieldAt{.now = offsetof(FootMovement, hang_rail_.next_node), .original = 0x1768},
        FieldAt{.now = offsetof(FootMovement, hang_rail_.manager), .original = 0x176C},
        FieldAt{.now = offsetof(FootMovement, input_), .original = 0x1770},
        FieldAt{.now = offsetof(FootMovement, anim_blender_), .original = 0x1774},
        FieldAt{.now = offsetof(FootMovement, model_), .original = 0x1778},
        FieldAt{.now = offsetof(FootMovement, trigger_), .original = 0x177C},
        FieldAt{.now = offsetof(FootMovement, physics_control_), .original = 0x1780},
        FieldAt{.now = offsetof(FootMovement, ride_), .original = 0x1784},
        FieldAt{.now = offsetof(FootMovement, skater_state_), .original = 0x1788},
        FieldAt{.now = offsetof(FootMovement, core_physics_), .original = 0x178C},
        FieldAt{.now = offsetof(FootMovement, tagging_), .original = 0x1790},
        FieldAt{.now = offsetof(FootMovement, floor_normal_), .original = 0x1794},
        FieldAt{.now = offsetof(FootMovement, running_), .original = 0x17A4},
        FieldAt{.now = offsetof(FootMovement, pad17a5_), .original = 0x17A5},
        FieldAt{.now = offsetof(FootMovement, barrier_.timed), .original = 0x17A8},
        FieldAt{.now = offsetof(FootMovement, barrier_.pad1), .original = 0x17A9},
        FieldAt{.now = offsetof(FootMovement, barrier_.since), .original = 0x17AC},
        FieldAt{.now = offsetof(FootMovement, standard_speed_), .original = 0x17B0},
        FieldAt{.now = offsetof(FootMovement, ledge_.feeler), .original = 0x17B4},
        FieldAt{.now = offsetof(FootMovement, ledge_.hit), .original = 0x1864},
        FieldAt{.now = offsetof(FootMovement, ledge_.padb1), .original = 0x1865},
        FieldAt{.now = offsetof(FootMovement, run_adjustment_), .original = 0x1868},
        FieldAt{.now = offsetof(FootMovement, blocked_), .original = 0x186C},
        FieldAt{.now = offsetof(FootMovement, pad186d_), .original = 0x186D},
        FieldAt{.now = offsetof(FootMovement, skid_time_), .original = 0x1870},
        FieldAt{.now = offsetof(FootMovement, push_was_full_), .original = 0x1874},
        FieldAt{.now = offsetof(FootMovement, pad1875_), .original = 0x1875},
        FieldAt{.now = offsetof(FootMovement, jump_.heading), .original = 0x1878},
        FieldAt{.now = offsetof(FootMovement, jump_.base_vel), .original = 0x1888},
        FieldAt{.now = offsetof(FootMovement, jump_.duration), .original = 0x1898},
        FieldAt{.now = offsetof(FootMovement, jump_.velocity), .original = 0x189C},
        FieldAt{.now = offsetof(FootMovement, jump_.target_height), .original = 0x18AC},
        FieldAt{.now = offsetof(FootMovement, push_.on), .original = 0x18B0},
        FieldAt{.now = offsetof(FootMovement, push_.pad1), .original = 0x18B1},
        FieldAt{.now = offsetof(FootMovement, push_.normal), .original = 0x18B4},
        FieldAt{.now = offsetof(FootMovement, push_.plane_distance), .original = 0x18C4},
        FieldAt{.now = offsetof(FootMovement, push_.height), .original = 0x18C8},
        FieldAt{.now = offsetof(FootMovement, hang_.along), .original = 0x18CC},
        FieldAt{.now = offsetof(FootMovement, hang_.up), .original = 0x18D0},
        FieldAt{.now = offsetof(FootMovement, hang_.out), .original = 0x18D4},
        FieldAt{.now = offsetof(FootMovement, hang_.anim_type), .original = 0x18D8},
        FieldAt{.now = offsetof(FootMovement, hang_.climb_scale), .original = 0x18DC},
        FieldAt{.now = offsetof(FootMovement, ladder_sign_), .original = 0x18E0},
        FieldAt{.now = offsetof(FootMovement, transition_.start), .original = 0x18E4},
        FieldAt{.now = offsetof(FootMovement, transition_.unknown10), .original = 0x18F4},
        FieldAt{.now = offsetof(FootMovement, transition_.pos), .original = 0x1904},
        FieldAt{.now = offsetof(FootMovement, transition_.start_offset), .original = 0x1914},
        FieldAt{.now = offsetof(FootMovement, transition_.display_offset), .original = 0x1918},
        FieldAt{.now = offsetof(FootMovement, transition_.facing), .original = 0x191C},
        FieldAt{.now = offsetof(FootMovement, transition_.rate), .original = 0x192C},
        FieldAt{.now = offsetof(FootMovement, transition_.turn), .original = 0x1930},
        FieldAt{.now = offsetof(FootMovement, transition_.climb_offset), .original = 0x1934},
        FieldAt{.now = offsetof(FootMovement, transition_.waiting), .original = 0x1944},
        FieldAt{.now = offsetof(FootMovement, transition_.done), .original = 0x1948},
        FieldAt{.now = offsetof(FootMovement, jump_unsteered_), .original = 0x1958},
        FieldAt{.now = offsetof(FootMovement, pad1959_), .original = 0x1959},
        FieldAt{.now = sizeof(FootMovement), .original = 0x1960},
    };
    static_assert(core::layout_32bit(std::ranges::all_of(kLayout, [](const FieldAt& field) { return field.now == field.original; })),
                  "layout must match the original");
}

// 0x00529F80
void FootMovement::update_camera_override()
{
    FootView* camera = walk_camera_;
    const maths::Vec4& facing = facing_;
    switch (frame_.anim) {
    case kAnimWait: {
        camera->set_override(true);
        // (while hang-moving, the hang move's facing)
        camera->forced_heading() = (transition_.waiting != 0) ? transition_.facing : facing;
        camera->set_override_rate(kCameraRate);
        return;
    }
    case kHangMoveRight: {
        // The facing turned 0.95 radians about y (sin / cos stored as floats, the sums rounded once).
        auto sine = static_cast<float>(maths::x87fn::sin(kHangTurn));
        auto cosine = static_cast<float>(maths::x87fn::cos(kHangTurn));
        camera->set_override(true);
        maths::Vec4& target = camera->forced_heading();
        const float x = facing.x;
        const float z = facing.z;
        target.x = static_cast<float>((maths::X87(z) * sine) + (maths::X87(cosine) * x));
        target.y = facing.y;
        target.z = static_cast<float>(-(maths::X87(x) * sine) + (maths::X87(z) * cosine));
        target.w = facing.w;
        camera->set_override_rate(kCameraRate);
        return;
    }
    case kHangMoveLeft: {
        maths::Vec4 turned = facing;
        turned.rotate_about_y(kHangTurnBack);
        set_camera_override(camera, &turned, kCameraRate);
        return;
    }
    case kHang:
        set_camera_override(camera, &facing, kCameraRate);
        return;
    case kLadderMoveUp:
    case kLadder:
    case kLadderMoveDown:
        camera->set_override(true);
        camera->forced_heading() = facing;
        camera->set_override_rate(kCameraRate);
        return;
    default:
        camera->set_override(false);
        return;
    }
}

// 0x0052A2C0
void FootMovement::update_anim_speed()
{
    void* animation = anim_blender_;
    // 0x00419B90: the animation's first channel's speed (and whether to send it over the network).
    auto set_speed = [animation](float speed, int send) {
        // (the other three are passed as integers: their bits)
        static_cast<AnimBlenderComponent*>(animation)->first_channel_47e_850(speed, std::bit_cast<float>(send), 0.0F,
                                                                             0.0F);
    };
    // The animation component's member function 0xBD4EDD44 with speed = `speed`.
    auto tell = [animation](float speed) {
        gsl::owner<script::Struct*> params = script::new_struct();
        params->push_float(checksums::Name{kSpeedName}, speed);
        static_cast<ObjectModule*>(animation)->invoke_method_by_name(kSetAnimSpeed, params, nullptr);
        if (params) {
            params->get_clear();
            script::delete_struct(params);
        }
    };
    switch (anim_speed_scaling_) {
    case 1: { // running
        if (!(standard_speed_ > 0.0F)) {
            return;
        }
        set_speed(speed_ / standard_speed_, 0);
        if (!physics_control_->board_missing()) {
            return;
        }
        tell(speed_ / standard_speed_);
        return;
    }
    case 2: { // hanging
        const float speed = speed_ / walk_parameter(kHangMoveAnimSpeed);
        tell(speed);
        set_speed(speed, 0);
        return;
    }
    case 3: { // on a ladder: also sent when it changed by 0.1 or more
        const float speed = speed_ / walk_parameter(kLadderMoveSpeed);
        tell(speed);
        auto* net = online::net_game_state().online_hub();
        if (net->in_net_game() && !(maths::x87fn::fabs(maths::X87(speed) - ladder_sign_) < kLadderSignTolerance)) {
            ladder_sign_ = speed;
            set_speed(speed, 1);
            return;
        }
        set_speed(speed, 0);
        return;
    }
    default:
        return;
    }
}

// 0x0052A620
void FootMovement::update_ride()
{
    objects::MovingSurfaceModule* ride = ride_;
    auto* tracker = ride->ride().get();
    if (!tracker) {
        return;
    }
    maths::Vec4& position = pos_;
    if (!tracker->entity().get_pull() || !tracker->tick_frame(&position)) {
        static_cast<MovingSurfaceModule*>(ride)->stop_riding(); // (what it stood on is gone)
        return;
    }
    tracker = ride->ride().get();
    position.x = append_one(tracker->carried().x, position.x);
    position.y = append_one(tracker->carried().y, position.y);
    position.z = append_one(tracker->carried().z, position.z);
    position.w = append_one(tracker->carried().w, position.w);
    if (!ride->ride()->turned()) {
        return;
    }
    maths::Vec4& facing = facing_;
    maths::Vec4 turned{};
    facing = ride->ride()->turn().rotate_vector(turned, facing);
    if (!(facing.y == 0.0F)) { // kept level
        facing.y = 0.0F;
        facing.make_unit();
    }
}

// 0x0052AB90
void FootMovement::leave_ride(maths::Vec4* velocity, float* vertical)
{
    objects::MovingSurfaceModule* ride = ride_;
    auto* tracker = ride->ride().get();
    maths::Vec4& carried = jump_.base_vel;
    if (tracker && tracker->entity().get_pull()) {
        carried = tracker->entity().get_pull()->vel(); // its velocity
        const maths::X87 heading = (maths::X87(carried.z) * velocity->z) +
                               (maths::X87(carried.y) * velocity->y) +
                               (maths::X87(carried.x) * velocity->x);
        if (heading > 0.0) {
            // moved on by it for the frame (x's product unrounded; y, z, w's stored first)
            const maths::X87 frame = frame_.length;
            auto y = static_cast<float>(frame * carried.y);
            auto z = static_cast<float>(frame * carried.z);
            auto w = static_cast<float>(frame * carried.w);
            maths::Vec4& position = pos_;
            position.x = static_cast<float>((frame * carried.x) + position.x);
            position.y = append_one(y, position.y);
            position.z = append_one(z, position.z);
            position.w = append_one(w, position.w);
        }
        *vertical = append_one(carried.y, *vertical);
        carried.y = 0.0F;
        velocity->x = append_one(carried.x, velocity->x);
        velocity->y = append_one(carried.y, velocity->y);
        velocity->z = append_one(carried.z, velocity->z);
        velocity->w = append_one(carried.w, velocity->w);
    } else {
        if (tracker) {
            static_cast<MovingSurfaceModule*>(ride)->stop_riding(); // (what it stood on is gone)
        }
        carried = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    }
    // The ride let go.
    ride = ride_;
    tracker = ride->ride().get();
    if (!tracker) {
        return;
    }
    ride->set_last_object(tracker->entity().get_pull());
    tracker->entity().get_release();
    memory::Hub::dealloc(tracker);
    ride->ride() = nullptr;
    ride->set_stop_time(get_now());
}

// 0x0052B2D0
void FootMovement::go_to_air()
{
    change_phase(1); // (the state: in the air)
    maths::Vec4& heading = jump_.heading;
    heading = entity()->vel();
    heading.y = 0.0F;
    heading.make_unit();
    leave_ride(&entity()->vel(), &entity()->vel().y);
    maths::Vec4& carried = jump_.base_vel;
    carried = entity()->vel();
    carried.y = 0.0F;
}

// 0x0052A180
int FootMovement::clip_finished_waiting(script::Struct* /*params*/, script::Script* /*script*/)
{
    apply_transition();
    return 1;
}

// 0x0052C280
int FootMovement::release_hang(script::Struct* /*params*/, script::Script* /*script*/)
{
    get_jump();
    return 1;
}

// 0x0052C290
int FootMovement::force_to_air_from_hang(script::Struct* /*params*/, script::Script* /*script*/)
{
    go_to_air();
    entity()->post_own_event(kAir, nullptr);
    return 1;
}

// 0x0052C2B0
void FootMovement::go_to_air_for(void* /*unused*/) { go_to_air(); }

// 0x0052D4B0
void FootMovement::tick_frame()
{
    // (not original: the physics validation's replayer, devtools/physrec.h - a walking skater's frame begins and ends
    // here, the core physics and adjust-physics components being suspended)
    struct WalkFrame {
        skater::SkaterPhysicsModule* core;
        explicit WalkFrame(skater::SkaterPhysicsModule* c) : core(c) { skater::physics_observer::walk_begin_frame(core); }
        ~WalkFrame() { skater::physics_observer::walk_end_frame(core); }
        WalkFrame(const WalkFrame&) = delete;
        WalkFrame& operator=(const WalkFrame&) = delete;
        WalkFrame(WalkFrame&&) = delete;
        WalkFrame& operator=(WalkFrame&&) = delete;
    } const observed(core_physics_);
    if (jump_held_ && (input_->pad_primary().stick_click_left().held_down() == 0U)) {
        jump_held_ = false;
    }
    const uint32_t previous_anim = frame_.anim;
    frame_.previous_anim = previous_anim;
    frame_.anim = 0;
    update_control();
    copy_from_object();
    maths::Vec4& position = pos_;
    old_pos_ = position;
    frame_.length = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    curb_.floating = false;
    position.y -= curb_.offset; // (put back below)
    update_run_adjustment();

    switch (phase_.state) {
    case 0:
        update_ground();
        break;
    case 1:
        update_air();
        break;
    case 2:
        update_hang(); // hanging
        break;
    case 3:
        update_ladder(); // on a ladder
        break;
    case 4:
        update_anim_wait();
        break;
    default:
        break;
    }
    if (halted(this)) {
        return;
    }

    // The step smoothing's height eases down unless held this frame.
    if (!curb_.floating) {
        const float rate = walk_parameter(kCurbFloatLerpDownRate);
        const maths::X87 offset = curb_.offset;
        curb_.offset = static_cast<float>((-offset * (maths::X87(rate) * frame_.length)) + offset);
    }
    position.y += curb_.offset;

    // (round T1WALK: every ground frame in a career whose game tried it so, kWalkAcidDropAtOnce)
    if (phase_.state == 0 &&
        (skater::career_physics::differs(skater::career_physics::EngineDifference::kWalkAcidDropAtOnce) ||
         static_cast<uint32_t>(get_now() - phase_.changed_at) > kStateTimeoutMs)) {
        skater::try_acid_drop(this); // (an acid drop)
        if (halted(this)) {
            return;
        }
    }
    ease_critical_point_offset();
    restore_display_offset();
    if (phase_.state == 0 || phase_.state == 1) {
        update_ground_below();
    }
    update_upright();
    copy_to_object();
    update_rotate_upright();
    clamp_skater_speed(previous_anim);
    entity()->post_own_event(frame_.anim, nullptr);
    update_anim_speed();
    update_camera_override();
    static_cast<skater::SkaterPhysicsModule*>(core_physics_)->update_focus_button();
    int& countdown = unknown710_;
    if (countdown > 0) {
        --countdown;
        if (countdown == 0) {
            locked_to_heading_ = false;
        }
    }
}

// 0x0052D300
void FootMovement::update_ground()
{
    update_ride();
    refresh_hit_cache();
    maths::Vec4& velocity = vel_;
    const bool scalar = skater::career_physics::differs(skater::career_physics::EngineDifference::kWalkGroundControlScalar);
    float speed = 0.0F;
    if (scalar) {
        // (round T1WALK) THUG.exe 0x00469C64-0x00469CA0: the one speed, |velocity|, through its ground control
        speed = static_cast<float>(maths::x87fn::sqrt(maths::X87(static_cast<float>(
            ((maths::X87(velocity.y) * velocity.y) + (maths::X87(velocity.x) * velocity.x)) +
            (maths::X87(velocity.z) * velocity.z)))));
        update_ground_speed(&speed);
    } else {
        update_ground_velocity(&velocity);
    }
    if (frame_.anim == kSkid) {
        const float pegged = walk_parameter(kPeggedDurationForSkid);
        if (skid_time_ < pegged) {
            frame_.anim = kStand;
        }
    }
    if (scalar) {
        // along the facing (0x00469CEA-0x00469D31)
        const maths::Vec4& facing = facing_;
        velocity = {.x = facing.x * speed, .y = facing.y * speed, .z = facing.z * speed, .w = speed * facing.w};
    }
    if (update_contacts()) {
        turn_facing_to_velocity();
    } else {
        blocked_ = false;
    }
    jump_unsteered_ = false;
    if (phase_.state != 0 || halted(this)) {
        clear_current_cache();
        return;
    }

    // Moved on by the velocity (x's move unrounded; y, z and w's stored first).
    const maths::X87 frame = frame_.length;
    maths::Vec4& position = pos_;
    auto y = static_cast<float>(frame * velocity.y);
    auto z = static_cast<float>(frame * velocity.z);
    auto w = static_cast<float>(frame * velocity.w);
    position.x = static_cast<float>((frame * velocity.x) + position.x);
    position.y += y;
    position.z += z;
    position.w += w;
    settle_onto_floor();

    if (phase_.state == 0 && !halted(this)) {
        update_curb_float();
        objects::MovingSurfaceModule* ride = ride_;
        if (const GameEntity* inside = moving_object_around(ride, &position, &old_pos_)) {
            report_inside(kReportInsideMovingGround, "WALKING_GROUND, within moving object");
            // Walk off with its velocity, facing that way when it is fast (over 10).
            velocity = inside->vel();
            velocity.y = 0.0F;
            up_speed_ = 0.0F;
            const maths::X87 length_sqr = (maths::X87(velocity.x) * velocity.x) +
                                      (maths::X87(velocity.y) * velocity.y) +
                                      (maths::X87(velocity.z) * velocity.z);
            if (length_sqr > 100.0) {
                facing_ = velocity / static_cast<float>(maths::x87fn::sqrt(length_sqr));
            }
        }
        static_cast<skater::SkaterPhysicsModule*>(core_physics_)->update_projectiles();
    }
    clear_current_cache();
}

// 0x0052CEF0
void FootMovement::update_air()
{
    const objects::PadSnapshot* pad = &input_->pad_primary();
    refresh_hit_cache();
    frame_.anim = kAir;
    steer_jump();
    if (!update_contacts()) {
        blocked_ = false;
    }
    if (halted(this)) {
        return;
    }
    update_push();
    check_ceiling();
    const maths::X87 gravity = static_cast<float>(get_gravity());

    // Moved on by the velocity and the extra velocity (each move unrounded), then by the vertical speed under
    // gravity.
    const maths::X87 frame = frame_.length;
    maths::Vec4& position = pos_;
    const maths::Vec4& velocity = vel_;
    for (int i = 0; i < 4; ++i) {
        position[i] = static_cast<float>((frame * velocity[i]) + position[i]);
    }
    maths::Vec4& extra = jump_.velocity;
    for (int i = 0; i < 4; ++i) {
        position[i] = static_cast<float>((frame * extra[i]) + position[i]);
    }
    float& vertical = up_speed_;
    position.y = static_cast<float>(((vertical * frame) - (frame * frame * gravity * kHalf)) + position.y);
    vertical = static_cast<float>(vertical - (gravity * frame));
    if (position.y > jump_.target_height) {
        extra = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    }
    static_cast<skater::SkaterPhysicsModule*>(core_physics_)->update_projectiles();
    const maths::Vec4& old_position = old_pos_;
    collide_air_move(&old_position, &position);
    if (phase_.state != 1 || halted(this)) {
        return;
    }

    // Grabbing a ledge or a ladder (not again within rehang_delay of letting go of one).
    if ((pad->shoulder_right_a().held_down() != 0U) && !jump_held_) {
        const int previous = phase_.previous;
        bool grab = true;
        if (previous == 2 || previous == 3 || previous == 4) {
            auto since = static_cast<float>(
                maths::X87(static_cast<uint32_t>(frame_clock::game_clock_time_since(phase_.changed_at))));
            grab = get_param(kRehangDelay) < since;
        }
        if (grab && (grab_rail(old_position, position) || grab_ladder(&old_position, &position))) {
            clear_current_cache();
            return;
        }
    }
    clear_current_cache();
    if ((pad->button_wedge().held_down() != 0U) && try_grind()) {
        return;
    }
    if (skater::try_walk_acid_drop(this)) { // (an acid drop)
        return;
    }
    check_sticker_slap();
    try_wallplant();
    if (halted(this)) {
        return;
    }

    // Inside a moving object: put back where it was, standing on it (a feeler 30 up and down through the object
    // finds it), stopped.
    const maths::Vec4 start = position;
    const maths::Vec4& offset = critical_point_offset_;
    maths::Vec4 to = position + offset;
    maths::Vec4 from = old_position + offset;
    if (!moving_object_around(ride_, &to, &from)) {
        return;
    }
    position = to - offset;
    report_inside(kReportInsideMovingAir, "WALKING_AIR, within moving object");
    render::ProbeRay storage;
    render::ProbeRay* feeler = &storage;
    const maths::Vec4 up = {.x = 0.0F, .y = 30.0F, .z = 0.0F, .w = 0.0F};
    const maths::Vec4 top = entity()->at_point() + up;
    feeler->change_origin(&top);
    const maths::Vec4 bottom = entity()->at_point() - up;
    feeler->change_finish(&bottom);
    if ((feeler->get_hit_shape(true, false) != 0) && feeler->hit_object_alive()) {
        ride_->ride_on(feeler->get_hit_object());
    }
    vel_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    vertical = 0.0F;
    collide_air_move(&position, &start);
}

// 0x0052AD10
void FootMovement::update_anim_wait()
{
    // Carried by what it rides on: the offset moved, the facing turned (kept level).
    objects::MovingSurfaceModule* ride = ride_;
    if (auto* tracker = ride->ride().get()) {
        if (!tracker->entity().get_pull() || !tracker->tick_frame(&pos_)) {
            static_cast<MovingSurfaceModule*>(ride)->stop_riding(); // (what it stood on is gone)
        } else {
            tracker = ride->ride().get();
            maths::Vec4& carried = transition_.climb_offset;
            carried.x += tracker->carried().x;
            carried.y += tracker->carried().y;
            carried.z += tracker->carried().z;
            carried.w += tracker->carried().w;
            tracker = ride->ride().get();
            if (tracker->turned()) {
                maths::Vec4& facing = transition_.facing;
                maths::Vec4 turned{};
                facing = tracker->turn().rotate_vector(turned, facing);
                if (!(facing.y == 0.0F)) {
                    facing.y = 0.0F;
                    facing.make_unit();
                }
            }
        }
    }

    // How far through the animation it is: the position between the two ends (plus what it was carried), the
    // facing turned back from the full turn as the turn's time passes, the height eased.
    float start = 0.0F;
    float current = 0.0F;
    float end = 0.0F;
    anim_blender_->get_times(&start, &current, &end);
    auto fraction = static_cast<float>((maths::X87(current) - start) / (maths::X87(end) - start));
    maths::Vec4 between{};
    walk::get_lerp(&between, &transition_.start, &transition_.pos, fraction);
    const maths::Vec4& carried = transition_.climb_offset;
    maths::Vec4& position = pos_;
    position.x = between.x + carried.x;
    position.y = between.y + carried.y;
    position.z = between.z + carried.z;
    position.w = between.w + carried.w;
    maths::X87 turn_part = fraction / maths::X87(transition_.rate);
    turn_part = std::min(turn_part, maths::X87(1.0));
    const maths::X87 turn = transition_.turn;
    const maths::X87 angle = (turn * turn_part) - turn;
    maths::Vec4& facing = facing_;
    facing = transition_.facing;
    const maths::X87 sine = maths::x87fn::sin(angle);
    const maths::X87 cosine = maths::x87fn::cos(angle);
    const maths::X87 x = facing.x;
    facing.x = static_cast<float>((cosine * x) + (sine * facing.z));
    facing.z = static_cast<float>(-(x * sine) + (cosine * facing.z));
    frame_.anim = kAnimWait;
    const maths::X87 low = transition_.start_offset;
    model_lift_ = static_cast<float>(((transition_.display_offset - low) * fraction) + low);
}

// 0x0052A700
void FootMovement::collide_air_move(const maths::Vec4* from, const maths::Vec4* to)
{
    render::ProbeRay storage;
    render::ProbeRay* feeler = &storage;
    feeler->line().start = *from;
    feeler->line().end = *to;
    if (feeler->get_hit_shape(true, false) == 0) {
        release_hit(feeler);
        return;
    }
    maths::Vec4& position = pos_;
    if (core::any(feeler->hit().face_flags_ & render::FaceFlag::kNotSkatable)) {
        // A wall: put 0.1 off it, the rest of the move slid along it - stopped 0.05 off anything that meets.
        put_off(&position, feeler, kWallGap);
        auto left = static_cast<float>(1.0 - feeler->reach());
        const maths::Seg& line = feeler->line();
        auto dx = line.end.x - line.start.x;
        auto dy = line.end.y - line.start.y;
        auto dz = line.end.z - line.start.z;
        const maths::X87 dw = maths::X87(line.end.w) - line.start.w;
        maths::Vec4 rest = {.x = dx * left, .y = dy * left, .z = dz * left, .w = static_cast<float>(dw * left)};
        rest.flatten_onto_plane(feeler->surface_dir());
        feeler->line().start = position;
        feeler->line().end = rest + position;
        if (feeler->get_hit_shape(true, false) != 0) {
            put_off(&position, feeler, kSlideGap);
        } else {
            position = feeler->line().end;
        }
        release_hit(feeler);
        return;
    }

    // Landed: on the ground, the ground's trigger kinds set off, the velocity kept only along the facing (relative
    // to what it landed on) - stopped when heading away, or slow (under sticky_land_threshold_speed) without
    // control.
    position = feeler->contact_pos();
    up_speed_ = 0.0F;
    change_phase(0);
    render::ProbeRay* ground = &ledge_.feeler;
    ground->get_assign(*feeler); // (the feeler copied)
    ledge_.hit = true;
    static_cast<ActivationZoneModule*>(trigger_)->probe_touches_zone(kWalkEvents0064c648, ground);
    if (!halted(this)) {
        floor_normal_ = feeler->surface_dir();
        objects::MovingSurfaceModule* ride = ride_;
        static_cast<MovingSurfaceModule*>(ride)->start_riding(feeler); // (what it landed on)
        maths::Vec4& velocity = vel_;
        ride = ride_;
        if (auto* tracker = ride->ride().get()) {
            if (!tracker->entity().get_pull()) {
                static_cast<MovingSurfaceModule*>(ride)->stop_riding(); // (what it stood on is gone)
            } else {
                velocity -= ride->ride()->entity().get_pull()->vel();
                velocity.y = 0.0F;
            }
        }
        const maths::Vec4& facing = facing_;
        const maths::X87 along = (maths::X87(velocity.z) * facing.z) +
                             (maths::X87(velocity.y) * facing.y) +
                             (maths::X87(velocity.x) * facing.x);
        bool stop = true;
        if (along > 0.0) {
            velocity.project_onto(facing);
            stop = false;
            if (control_.deflection == 0.0F) {
                auto speed = static_cast<float>(maths::x87fn::sqrt((maths::X87(velocity.x) * velocity.x) +
                                                          (maths::X87(velocity.y) * velocity.y) +
                                                          (maths::X87(velocity.z) * velocity.z)));
                stop = get_param(kStickyLandThresholdSpeed) > speed;
            }
        }
        if (stop) {
            velocity = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        }
        critical_point_offset_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        input_->pad_primary().pos_x().forget_let_go(); // (a button's release taken)
        frame_.anim = kLand;
    }
    release_hit(feeler);
}

// 0x0052B370
void FootMovement::settle_onto_floor()
{
    // A feeler from snap_up_height above to snap_down_height below the position.
    render::ProbeRay storage;
    render::ProbeRay* feeler = &storage;
    maths::Vec4& position = pos_;
    feeler->line().start = position;
    feeler->line().start.y += walk_parameter(kSnapUpHeight);
    feeler->line().end = position;
    feeler->line().end.y -= walk_parameter(kSnapDownHeight);
    if ((feeler->get_hit_shape(true, false) != 0) &&
        !(core::any(feeler->hit().face_flags_ & render::FaceFlag::kNotSkatable))) {
        // Onto the ground (a big step told to the object as an event); a step up, or down more than 3, goes into
        // the step smoothing's height.
        const float step = feeler->contact_pos().y - position.y;
        const float unnoticed = walk_parameter(kMaxUnnoticedGroundSnap);
        if (maths::x87fn::fabs(step) > unnoticed) {
            entity()->post_own_event(step > 0.0F ? kSteppedUp : kSteppedDown, nullptr);
        }
        position.y = feeler->contact_pos().y;
        if (step > 0.0F || step < kBigStepDown) {
            const maths::X87 offset = maths::X87(curb_.offset) - step;
            curb_.offset = offset < 0.0 ? 0.0F : static_cast<float>(offset);
        }
        // Onto other collision: the old ground's and the new ground's trigger kinds set off.
        render::ProbeRay* ground = &ledge_.feeler;
        if (ground->hit().object != feeler->hit().object) {
            if (ledge_.hit) {
                static_cast<ActivationZoneModule*>(trigger_)->probe_touches_zone(kWalkEvents0064c660, ground);
                if (halted(this)) {
                    return;
                }
            }
            static_cast<ActivationZoneModule*>(trigger_)->probe_touches_zone(kWalkEvents0064c654, feeler);
            if (halted(this)) {
                return;
            }
        }
        ground->get_assign(*feeler); // (the feeler copied)
        ledge_.hit = true;
        floor_normal_ = feeler->surface_dir();
        static_cast<MovingSurfaceModule*>(ride_)->start_riding(feeler); // (what it stands on)
        // (the terrain byte, passed as the dword there)
        static_cast<RiderPoseState*>(skater_state_)
            ->set_surface_kind(feeler->hit().terrain);
        release_hit(feeler);
        return;
    }

    // No ground (or only a wall): off the wall, then off the edge - unless a hang, a drop or a ladder takes over.
    if (feeler->get_hit_shape(true, false) != 0) {
        put_off(&position, feeler, kWallGap);
    }
    if (ledge_.hit) {
        static_cast<ActivationZoneModule*>(trigger_)->probe_touches_zone(kWalkEvents0064c630, &ledge_.feeler);
        if (halted(this)) {
            release_hit(feeler);
            return;
        }
    }
    if (input_->pad_primary().button_wedge().held_down() != 0U) {
        maths::Vec4& old_position = old_pos_;
        if (position == old_position) {
            old_position.y += kNudge; // (so the two differ)
        }
        if (try_grind()) {
            release_hit(feeler);
            return;
        }
    }
    if (climb_onto_top() || drop_to_hang()) {
        release_hit(feeler);
        return;
    }
    change_phase(1);
    jump_.heading = facing_;
    leave_ride(&vel_, &up_speed_);
    frame_.anim = kWalkOffEdge;
    entity()->announce(kSkaterOffEdge, nullptr, 0.0F);
    release_hit(feeler);
}

// 0x0052AF40
void FootMovement::get_begin(bool on_ground)
{
    phase_.changed_at = get_now();
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kWalkRotateUprightOnDismount) &&
        begin_upright_turn()) {
        on_ground = false;
    }
    if (on_ground) {
        change_phase(0);
        floor_normal_ = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 1.0F};
        ledge_.hit = false;
        entity()->vel().y = 0.0F;
        off_vert_ = false;
    } else {
        change_phase(1);
        // Off a vert ramp (the skater's flag +0x30) with a turn under way: thrown out along the object's forward
        // axis turned on (by +0x730 about +0x734) times initial_vert_vel_boost.
        if ((core_physics_->state()->flag(PoseFlag::kVertAir).on != 0U) && !(upright_.time == 0.0F)) {
            maths::Vec4 forward = core::at(entity()->basis_frame().row, 2);
            forward.rotate_about_axis(upright_.axis, upright_.angle);
            const maths::X87 boost = walk_parameter(kInitialVertVelBoost);
            maths::Vec4& velocity = entity()->vel();
            auto z = static_cast<float>(forward.z * boost);
            auto w = static_cast<float>(forward.w * boost);
            if (skater::career_physics::differs(
                    skater::career_physics::EngineDifference::kWalkRotateUprightOnDismount)) {
                // (not original: THUG.exe's get_begin stores every product first, 0x004674CA-0x00467523)
                velocity.x += static_cast<float>(forward.x * boost);
                velocity.y += static_cast<float>(forward.y * boost);
            } else {
                velocity.x = static_cast<float>((forward.x * boost) + velocity.x); // (x and y's products unrounded)
                velocity.y = static_cast<float>((forward.y * boost) + velocity.y);
            }
            velocity.z += z;
            velocity.w += w;
        }
        if (core_physics_->state()->flag(PoseFlag::kVertAir).on == 0U) {
            jump_unsteered_ = true;
        }
        // The heading: the velocity flattened, else the forward axis flattened, else the up axis reversed and
        // flattened; made unit length.
        maths::Vec4& heading = jump_.heading;
        heading = entity()->vel();
        heading.y = 0.0F;
        maths::X87 length =
            maths::x87fn::sqrt(((maths::X87(heading.x) * heading.x) + (maths::X87(heading.y) * heading.y)) +
                      (maths::X87(heading.z) * heading.z));
        if (length < kMinHeadingLength) {
            heading = core::at(entity()->basis_frame().row, 2);
            heading.y = 0.0F;
            length = maths::x87fn::sqrt(
                ((maths::X87(heading.z) * heading.z) + (maths::X87(heading.x) * heading.x)) +
                (maths::X87(heading.y) * heading.y));
            if (length < kMinHeadingLength) {
                heading = -core::at(entity()->basis_frame().row, 1);
                heading.y = 0.0F;
                length = maths::x87fn::sqrt(
                    ((maths::X87(heading.x) * heading.x) + (maths::X87(heading.y) * heading.y)) +
                    (maths::X87(heading.z) * heading.z));
            }
        }
        const maths::X87 inverse = 1.0 / length;
        heading.x = static_cast<float>(inverse * heading.x);
        heading.y = static_cast<float>(inverse * heading.y);
        heading.z = static_cast<float>(inverse * heading.z);
        heading.w = static_cast<float>(inverse * heading.w);
        leave_ride(&entity()->vel(), &entity()->vel().y);
        jump_.duration = 0.0F;
        push_.on = false;
        off_vert_ = (core_physics_->state()->flag(PoseFlag::kVertAir).on != 0U) ||
                    (core_physics_->state()->flag(PoseFlag::kNoAcidDrop).on != 0U);
    }
    curb_.offset = 0.0F;
    leaving_.to = 0;
    frame_.previous_anim = 0;
    jump_held_ = true;
    critical_point_offset_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    model_lift_ = 0.0F;
    tagging_->set_countdown(0);
    locked_to_heading_ = false;
}

// NOT ORIGINAL (round T1WALK) - THUG.exe 0x00467270's start (kWalkRotateUprightOnDismount).
bool FootMovement::begin_upright_turn()
{
    maths::Mat4& basis = entity()->basis_frame();
    const maths::Vec4& up = core::at(basis.row, 1);
    if (!(up.y <= kNearlyUpright)) {
        upright_.time = 0.0F;
        return false;
    }
    if (up.y <= -kNearlyUpright) {
        // upside down: about the right axis, half a turn
        upright_.axis = core::at(basis.row, 0);
        upright_.angle = kHalfTurn;
    } else {
        upright_.axis = {.x = -up.z, .y = 0.0F, .z = up.x, .w = 1.0F};
        const float cosine = up.y < -1.0F ? -1.0F : (up.y > 1.0F ? 1.0F : up.y);
        upright_.angle = static_cast<float>(maths::x87fn::acos(maths::X87(cosine)));
    }
    upright_.time = walk_parameter(kRotateUprightDuration);
    if (!(0.0F > up.y)) {
        return false;
    }
    // Below the horizontal: 6 out along the up, into the air.
    const maths::Vec4 lift = {.x = static_cast<float>(maths::X87(up.x) * kUpsideDownLift),
                              .y = static_cast<float>(maths::X87(up.y) * kUpsideDownLift),
                              .z = static_cast<float>(maths::X87(up.z) * kUpsideDownLift),
                              .w = static_cast<float>(maths::X87(up.w) * kUpsideDownLift)};
    maths::Vec4& at = entity()->at_point();
    at = {.x = at.x + lift.x, .y = at.y + lift.y, .z = at.z + lift.z, .w = at.w + lift.w};
    return true;
}

// 0x0052B7D0
void FootMovement::get_jump()
{
    // How high: on the ground or in the air by how long jump has been held (from min_jump_factor up to 1 at
    // hold_time_for_max_jump); off a hang or a ladder hang_jump_factor.
    float factor = 0.0F;
    switch (phase_.state) {
    case 0:
    case 1: {
        const float hold = walk_parameter(kHoldTimeForMaxJump);
        auto* button = &input_->pad_primary().pos_x();
        const maths::X87 held = static_cast<uint32_t>(button->get_held_millis()) / maths::X87(hold);
        const float fraction = held > 1.0 ? 1.0F : static_cast<float>(held);
        const float minimum = walk_parameter(kMinJumpFactor);
        factor = static_cast<float>(((1.0 - minimum) * fraction) + minimum);
        break;
    }
    case 2:
    case 3:
    case 4:
        factor = walk_parameter(kHangJumpFactor);
        break;
    default:
        break;
    }
    if (phase_.state == 0 && ledge_.hit) {
        static_cast<ActivationZoneModule*>(trigger_)->probe_touches_zone(
            kWalkEvents0064c63c,
            &ledge_.feeler); // (the ground's jump triggers)
        if (halted(this)) {
            skater::jump_log::walk_jump(this, "Walk_Jump", "a jump trigger at the ledge took it over", factor); // (not original)
            return;
        }
    }
    skater::jump_log::walk_jump(this, "Walk_Jump", nullptr, factor); // (not original: [debug] jump_log)
    entity()->vel().y = walk_parameter(kJumpVelocity) * factor;

    maths::Vec4& heading = jump_.heading;
    const maths::Vec4& facing = facing_;
    switch (phase_.state) {
    case 0:
    case 1: {
        // Running: pushed along the control's direction at least as fast as jump_horiz_speed (scaled by how far
        // the control is pushed, over the run speed's range); the heading the velocity's when moving.
        copy_from_object();
        maths::Vec4& velocity = vel_;
        if (control_.deflection == 0.0F) {
            heading = facing;
        } else {
            auto push = static_cast<float>(get_control_speed()); // (how far the control is pushed, 0 - 1)
            const float scaled = get_param(kJumpHorizSpeed) * push;
            auto speed = static_cast<float>(scaled / run_speed());
            const maths::Vec4& direction = control_.heading;
            const maths::X87 along =
                ((maths::X87(velocity.z) * direction.z) + (maths::X87(velocity.y) * direction.y)) +
                (maths::X87(velocity.x) * direction.x);
            if (along > 0.0) {
                velocity.project_onto(direction);
                const maths::X87 length = maths::x87fn::sqrt(
                    ((maths::X87(velocity.x) * velocity.x) + (maths::X87(velocity.y) * velocity.y)) +
                    (maths::X87(velocity.z) * velocity.z));
                if (length < speed) {
                    velocity.set_length(speed);
                }
            } else {
                velocity = speed * direction;
            }
            heading = direction;
            facing_ = direction;
        }
        plan_jump_over_obstruction();
        const maths::X87 length_sqr =
            ((maths::X87(velocity.x) * velocity.x) + (maths::X87(velocity.y) * velocity.y)) +
            (maths::X87(velocity.z) * velocity.z);
        if (length_sqr > kMovingSqr) {
            heading = velocity;
            heading /= static_cast<float>(maths::x87fn::sqrt(length_sqr));
        } else {
            heading = facing;
        }
        copy_to_object();
        break;
    }
    case 2: // hanging: off the ledge's plane, kept level
        push_.on = true;
        push_.normal = facing;
        push_.plane_distance = hang_plane(this);
        push_.height = pos_.y - hang_.up;
        entity()->vel().x = 0.0F;
        entity()->vel().z = 0.0F;
        heading = facing;
        break;
    case 3: // on a ladder
        entity()->vel().x = 0.0F;
        entity()->vel().z = 0.0F;
        heading = facing;
        break;
    case 4: // moving along a hang: the plane along the facing it had when the hang began
        push_.on = true;
        push_.plane_distance = hang_plane(this);
        entity()->vel().x = 0.0F;
        entity()->vel().z = 0.0F;
        heading = facing;
        break;
    default:
        break;
    }
    leave_ride(&entity()->vel(), &entity()->vel().y);
    change_phase(1);
    entity()->announce(kSkaterJump, nullptr, 0.0F);
}

// 0x0052BC70
bool FootMovement::try_barrier_jump()
{
    if (core_physics_->state()->flag(PoseFlag::kBailing).on != 0U) {
        return false;
    }
    static const std::array<int, 3> kAhead = {{0, 1, 6}}; // the contacts ahead: straight on and either side of it

    const float highest = walk_parameter(kBarrierJumpHighestBarrier);
    const float reach = walk_parameter(kFeelerLength) * 3.0F;
    const float feeler_height = walk_parameter(kProbeElevation);
    auto step = static_cast<float>((maths::X87(highest) - feeler_height) * kNinth);
    render::ProbeRay feeler_storage;
    render::ProbeRay* feeler = &feeler_storage;

    // The collision near it: `reach` + 1 to each side, from its feet to above the highest barrier.
    const maths::Vec4& position = pos_;
    auto side = static_cast<float>(maths::X87(reach) + 1.0);
    maths::BBox box;
    box.max = {.x = side + position.x, .y = static_cast<float>(maths::X87(highest) + 1.0) + position.y,
               .z = side + position.z, .w = static_cast<float>(maths::X87(position.w) + 1.0)};
    box.min = {.x = position.x - side, .y = position.y, .z = position.z - side,
               .w = static_cast<float>(maths::X87(position.w) - 1.0)};
    render::HitMeshCache cache_storage;
    render::HitMeshCache* cache = &cache_storage;
    cache->tick_frame(box);
    feeler->set_hit_cache(cache);

    // Clear: a contact ahead, facing the control's direction head-on (within barrier_jump_max_angle), with nothing in
    // the way at the highest barrier's height.
    bool clear = false;
    for (const int index : kAhead) {
        auto& contact = contact_at(this, index);
        if (!contact.hit || (core::any(contact.feeler.hit().face_flags_ & render::FaceFlag::kNotSkatable))) {
            continue;
        }
        const maths::X87 limit = maths::x87fn::cos(walk_parameter(kBarrierJumpMaxAngle) * kDegrees);
        const maths::Vec4& control = control_.heading;
        const maths::X87 facing_it = ((maths::X87(control.z) * contact.normal.z) +
                                  (maths::X87(control.y) * contact.normal.y)) +
                                 (maths::X87(control.x) * contact.normal.x);
        if (-limit < facing_it) {
            contact.clear = false;
            continue;
        }
        maths::Vec4& start = feeler->line().start;
        start = position;
        start.y = position.y + highest;
        maths::Vec4 direction{};
        get_turned_facing(&direction, index); // (the contact's direction)
        maths::Vec4& end = feeler->line().end;
        end.x = static_cast<float>(maths::X87(reach) * direction.x) + start.x;
        end.y = static_cast<float>(maths::X87(reach) * direction.y) + start.y;
        end.z = static_cast<float>(maths::X87(reach) * direction.z) + start.z;
        end.w = static_cast<float>((maths::X87(reach) * direction.w) + start.w);
        contact.clear = (feeler->get_hit_shape(true, false) == 0);
        if (contact.clear) {
            clear = true;
        }
    }
    if (!clear) {
        release_hit(feeler);
        return false;
    }

    // How high the barrier is: from the highest barrier down in ninths until each clear contact's feeler meets it.
    const maths::Vec4& facing = facing_;
    float top = highest + position.y;
    for (const int index : kAhead) {
        const auto& contact = contact_at(this, index);
        if (!contact.hit || !contact.clear) {
            continue;
        }
        maths::Vec4& start = feeler->line().start;
        start = position;
        start.y = position.y + highest;
        const maths::X87 angle = index * kSeventhTurn;
        const maths::X87 cosine = maths::x87fn::cos(angle);
        const maths::X87 sine = maths::x87fn::sin(angle);
        auto x = static_cast<float>((cosine * facing.x) - (sine * facing.z));
        maths::Vec4& end = feeler->line().end;
        end.x = static_cast<float>(maths::X87(x) * reach) + start.x;
        end.y = static_cast<float>(maths::X87(reach) * 0.0) + start.y;
        end.z = static_cast<float>(((sine * facing.x) + (cosine * facing.z)) * reach) + start.z;
        end.w = reach + start.w;
        int tries = kLedgeTries;
        bool hit = false;
        for (bool again = true; again; again = !hit && tries != 0) {
            start.y = start.y - step;
            end.y = end.y - step;
            --tries;
            hit = (feeler->get_hit_shape(true, false) != 0);
        }
        top = std::min(top, start.y);
    }

    // Over it: up fast enough to clear it by barrier_jump_min_clearance.
    const float clearance = walk_parameter(kBarrierJumpMinClearance);
    auto rise = static_cast<float>(((maths::X87(clearance) + top) + step) - position.y);
    const maths::X87 gravity = static_cast<float>(get_gravity());
    auto speed = static_cast<float>(maths::x87fn::sqrt(gravity * rise * kJumpSpeedFactor));
    if (ledge_.hit) {
        static_cast<ActivationZoneModule*>(trigger_)->probe_touches_zone(
            kWalkEvents0064c63c,
            &ledge_.feeler); // (the ground's jump triggers)
        if (halted(this)) {
            release_hit(feeler);
            return true;
        }
    }
    up_speed_ = speed;
    change_phase(1);
    jump_.heading = facing_;
    leave_ride(&vel_, &up_speed_);
    frame_.anim = kJump;
    entity()->announce(kSkaterJump, nullptr, 0.0F);
    entity()->clear_event_handler(kJumpRequested);
    release_hit(feeler);
    return true;
}

// A contact's normal flattened and made unit length; how fast the object hit moves along it (not what it rides).
void FootMovement::flatten_contact(Contact& contact, render::ProbeRay* feeler)
{
    maths::Vec4& normal = contact.normal;
    const maths::X87 length =
        maths::x87fn::sqrt(((maths::X87(normal.x) * normal.x) + (maths::X87(normal.y) * normal.y)) +
                  (maths::X87(normal.z) * normal.z));
    if (length > 0.0) {
        const maths::X87 inverse = 1.0 / length;
        normal.x = static_cast<float>(inverse * normal.x);
        normal.y = static_cast<float>(inverse * normal.y);
        normal.z = static_cast<float>(inverse * normal.z);
    }
    contact.object_speed_ = 0.0F;
    if (feeler->hit_object_alive()) {
        objects::MovingSurfaceModule* ride = ride_;
        bool ridden = false;
        if (auto* tracker = ride->ride().get()) {
            if (!tracker->entity().get_pull()) {
                static_cast<MovingSurfaceModule*>(ride)->stop_riding(); // (what it stood on is gone)
            } else {
                ridden = tracker->entity().get_pull() == feeler->get_hit_object();
            }
        }
        if (!ridden) {
            const maths::Vec4& moving = feeler->get_hit_object()->vel();
            contact.object_speed_ = static_cast<float>(
                ((maths::X87(moving.z) * normal.z) + (maths::X87(moving.y) * normal.y)) +
                (maths::X87(moving.x) * normal.x));
        }
    }
}

// On foot: a barrier jump, a climb onto what is below, a halt (true: update_contacts ends there); else the push
// down steep ground.
bool FootMovement::stop_on_foot(render::ProbeRay* feeler)
{
    maths::Vec4& position = pos_;
    // Walking into a barrier ahead for barrier_jump_delay: a jump over it (or another kind of jump) tried.
    if ((contact_at(this, 0).hit || contact_at(this, 1).hit || contact_at(this, kBarrierSideContact).hit) &&
        control_full_) {
        if (!barrier_.timed) {
            barrier_.since = get_now();
            barrier_.timed = true;
        }
        const int since = barrier_.since;
        const float delay = walk_parameter(kBarrierJumpDelay);
        auto elapsed = static_cast<uint32_t>(frame_clock::game_clock_elapsed() + (clock_offset() - since));
        if (maths::X87(elapsed) > delay && (climb_onto_bottom(false) || try_barrier_jump())) {
            release_hit(feeler);
            return true;
        }
    } else {
        barrier_.timed = false;
    }
    if ((input_->pad_primary().shoulder_right_a().held_down() != 0U) && !jump_held_ && climb_onto_bottom(true)) {
        release_hit(feeler);
        return true;
    }
    if (halted(this)) {
        release_hit(feeler);
        return true;
    }
    // On steep ground: pushed down the slope by push_strength.
    if (phase_.state == 0 && floor_normal_.y < kSteepGround) {
        const maths::Vec4& ground = floor_normal_;
        float x = ground.x;
        float y = 0.0F;
        float z = ground.z;
        const float w = ground.w;
        const maths::X87 length = maths::x87fn::sqrt((maths::X87(x) * x) + (maths::X87(z) * z));
        if (length > 0.0) {
            const maths::X87 inverse = 1.0 / length;
            x = static_cast<float>(x * inverse);
            y = static_cast<float>(0.0 * inverse);
            z = static_cast<float>(z * inverse);
        }
        const maths::X87 push = maths::X87(walk_parameter(kPushStrength)) * frame_.length;
        position.x = static_cast<float>((x * push) + position.x);
        position.y = static_cast<float>((y * push) + position.y);
        position.z = static_cast<float>((z * push) + position.z);
        position.w = static_cast<float>((w * push) + position.w);
    }
    return false;
}

// In a corner (two contacts facing apart): stopped (true).
bool FootMovement::stop_in_corner(render::ProbeRay* feeler)
{
    for (int first_slot = 0; first_slot < objects::kWalkContactCount; ++first_slot) {
        const auto& first = contact_at(this, first_slot);
        if (!first.hit) {
            continue;
        }
        for (int second_slot = first_slot + 1; second_slot < objects::kWalkContactCount; ++second_slot) {
            const auto& second = contact_at(this, second_slot);
            if (!second.hit) {
                continue;
            }
            const maths::X87 apart = ((maths::X87(first.normal.z) * second.normal.z) +
                                  (maths::X87(first.normal.y) * second.normal.y)) +
                                 (maths::X87(second.normal.x) * first.normal.x);
            if (apart <= 0.0) {
                halt(this);
                release_hit(feeler);
                return true;
            }
        }
    }
    return false;
}

// 0x0052C2C0
bool FootMovement::update_contacts()
{
    const float reach = walk_parameter(kFeelerLength);
    const float feeler_height = walk_parameter(kProbeElevation);
    render::ProbeRay storage;
    render::ProbeRay* feeler = &storage;
    maths::Vec4& position = pos_;
    maths::Vec4& velocity = vel_;
    const maths::Vec4& facing = facing_;

    // The eight feelers: seven around it at feeler_height, a seventh of a turn apart from the facing, and in the air
    // one along this frame's fall.
    bool any = false;
    for (int i = 0; i < objects::kWalkContactCount; ++i) {
        maths::Vec4& start = feeler->line().start;
        maths::Vec4& end = feeler->line().end;
        if (i == kFloorContact) {
            if (phase_.state != 1) {
                contact_at(this, kFloorContact).hit = false;
                continue;
            }
            const float frame = frame_.length;
            const maths::Vec4& offset = critical_point_offset_;
            const float z = position.z + offset.z;
            const float y = position.y + offset.y;
            const float x = offset.x + position.x;
            const maths::X87 w = maths::X87(position.w) + offset.w;
            start = {.x = x, .y = y, .z = z, .w = static_cast<float>(w)};
            const float move_w = frame * velocity.w;
            const float move_z = frame * velocity.z;
            const float move_y = frame * velocity.y;
            const float move_x = frame * velocity.x;
            end = {.x = move_x + x, .y = move_y + y, .z = move_z + z, .w = static_cast<float>(w + move_w)};
            const float fall = up_speed_ * frame;
            const maths::X87 gravity = static_cast<float>(get_gravity());
            end.y =
                static_cast<float>((fall - (gravity * (maths::X87(frame) * frame) * kSteepGround)) + end.y);
        } else {
            start = position;
            start.y = position.y + feeler_height;
            const maths::X87 angle = i * kSeventhTurn;
            const maths::X87 cosine = maths::x87fn::cos(angle);
            const maths::X87 sine = maths::x87fn::sin(angle);
            auto x = static_cast<float>((cosine * facing.x) - (sine * facing.z));
            auto z = static_cast<float>(((sine * facing.x) + (cosine * facing.z)) * reach);
            const float y = static_cast<float>(maths::X87(reach) * 0.0) + position.y;
            end = {.x = static_cast<float>(maths::X87(x) * reach) + position.x, .y = y + feeler_height, .z = z + position.z,
                   .w = reach + position.w};
        }
        auto& contact = contact_at(this, i);
        contact.hit = (feeler->get_hit_shape(true, false) != 0);
        if (!contact.hit) {
            continue;
        }
        if (i == kFloorContact && feeler->surface_dir().y > kFloorBelow) { // (a floor below: not a contact)
            contact.hit = false;
            continue;
        }
        contact.feeler.get_assign(*feeler); // (the feeler copied)
        // The normal flattened and made unit length; how fast the object hit moves along it (not what it rides).
        contact.normal = feeler->surface_dir();
        contact.normal.y = 0.0F;
        any = true;
        flatten_contact(contact, feeler);
    }

    if (phase_.state == 0) {
        if (stop_on_foot(feeler)) {
            return false;
        }
    }
    if (!any) {
        release_hit(feeler);
        return false;
    }

    // Pushed out of what is close: within push_feeler_length (as a part of feeler_length) of a contact.
    for (int i = 0; i < objects::kWalkContactCount; ++i) {
        const auto& contact = contact_at(this, i);
        if (!contact.hit) {
            continue;
        }
        const float distance = contact.feeler.reach();
        if (walk_parameter(kPushFeelerLength) / maths::X87(reach) > distance) {
            const maths::X87 push = maths::X87(walk_parameter(kPushStrength)) * frame_.length;
            position.x = static_cast<float>((contact.normal.x * push) + position.x);
            position.y = static_cast<float>((contact.normal.y * push) + position.y);
            position.z = static_cast<float>((contact.normal.z * push) + position.z);
            position.w = static_cast<float>((contact.normal.w * push) + position.w);
        }
    }

    // Only the contacts it is moving into (faster than they move away) count.
    bool pressing = false;
    for (int i = 0; i < objects::kWalkContactCount; ++i) {
        auto& contact = contact_at(this, i);
        if (!contact.hit) {
            continue;
        }
        const maths::X87 into = ((maths::X87(velocity.z) * contact.normal.z) +
                             (maths::X87(contact.normal.x) * velocity.x)) +
                            (maths::X87(velocity.y) * contact.normal.y);
        if (into >= contact.object_speed_) {
            contact.hit = false;
        } else {
            pressing = true;
        }
    }
    if (!pressing) {
        release_hit(feeler);
        return false;
    }

    // In a corner (two of them facing apart): stopped.
    if (stop_in_corner(feeler)) {
        return true;
    }

    // Slid along them: the part of the velocity into each taken off (the fall's first, then the front ones'); stopped
    // if that turns it back.
    static const std::array<int, 8> kOrder = {{7, 4, 3, 5, 2, 6, 1, 0}};
    maths::X87 x = velocity.x; // (x and w are kept unrounded, as on the x87's stack)
    float y = velocity.y;
    float z = velocity.z;
    maths::X87 w = velocity.w;
    for (const int contact_slot : kOrder) {
        const auto& contact = contact_at(this, contact_slot);
        if (!contact.hit) {
            continue;
        }
        const maths::Vec4& normal = contact.normal;
        const maths::X87 into =
            ((maths::X87(z) * normal.z) + (maths::X87(y) * normal.y)) + (x * normal.x);
        if (into >= contact.object_speed_) {
            continue;
        }
        const maths::X87 excess = into - contact.object_speed_;
        auto off_w = static_cast<float>(excess * normal.w);
        auto off_z = static_cast<float>(excess * normal.z);
        auto nudge_along_y = static_cast<float>(excess * normal.y);
        x -= excess * normal.x;
        y = y - nudge_along_y;
        z = z - off_z;
        w -= off_w;
        const maths::X87 still =
            ((maths::X87(z) * velocity.z) + (maths::X87(y) * velocity.y)) + (x * velocity.x);
        if (still <= 0.0) {
            halt(this);
            release_hit(feeler);
            return true;
        }
    }

    // No faster than it was going along the new direction.
    auto w_rounded = static_cast<float>(w);
    const maths::X87 length = maths::x87fn::sqrt(((x * x) + (maths::X87(z) * z)) + (maths::X87(y) * y));
    auto length_rounded = static_cast<float>(length);
    maths::X87 new_x = 0.0;
    float new_y = 0.0F;
    float new_z = 0.0F;
    float new_w = 0.0F;
    if (length <= kStillLength) {
        new_x = 0.0;
        new_y = 0.0F;
        new_z = 0.0F;
        new_w = 1.0F;
    } else {
        const maths::X87 inverse = 1.0 / length_rounded;
        auto unit_x = static_cast<float>(inverse * x);
        auto unit_y = static_cast<float>(y * inverse);
        auto unit_z = static_cast<float>(z * inverse);
        auto unit_w = static_cast<float>(w * inverse);
        auto along = static_cast<float>(
            ((maths::X87(unit_z) * velocity.z) + (maths::X87(unit_y) * velocity.y)) +
            (maths::X87(unit_x) * velocity.x));
        if (length_rounded > along) {
            new_w = unit_w * along;
            new_z = unit_z * along;
            new_y = unit_y * along;
            new_x = maths::X87(unit_x) * along;
        } else {
            new_x = x;
            new_y = y;
            new_z = z;
            new_w = w_rounded;
        }
    }

    // Blocked: slowed to under half its speed.
    const maths::X87 before =
        ((maths::X87(velocity.x) * velocity.x) + (maths::X87(velocity.y) * velocity.y)) +
        (maths::X87(velocity.z) * velocity.z);
    if (before <= kStillSqr) {
        blocked_ = false;
    } else {
        const maths::X87 after =
            ((new_x * new_x) + (maths::X87(new_z) * new_z)) + (maths::X87(new_y) * new_y);
        blocked_ = after / before < kMostlyStopped;
    }
    velocity = {.x = static_cast<float>(new_x), .y = new_y, .z = new_z, .w = new_w};

    // The run animation's speed follows (kept at least min_anim_run_speed) unless it is already that slow.
    auto speed = static_cast<float>(
        maths::x87fn::sqrt(((maths::X87(velocity.x) * velocity.x) + (maths::X87(velocity.y) * velocity.y)) +
                  (maths::X87(velocity.z) * velocity.z)));
    if (speed_ > walk_parameter(kMinAnimRunSpeed)) {
        speed_ = speed;
        const float minimum = walk_parameter(kMinAnimRunSpeed);
        speed_ = minimum > speed ? minimum : speed;
    }
    release_hit(feeler);
    return true;
}

} // namespace objects

