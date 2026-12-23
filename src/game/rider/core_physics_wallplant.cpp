// The skater's wall plants and the start of a wall ride.
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include <cmath>
#include <cstdint>

#include "base/core/dbg.h"
#include "base/core/enum_ops.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/movable_contact.h"
#include "engine/objects/entity.h"
#include "engine/objects/trigger_component.h"
#include "game/rider/career_physics.h"
#include "game/rider/walk_hang.h"
#include "game/skate/ported_career.h"
#include "engine/script/param_struct.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/tagging.h"
#include "game/rider/thaw_bmx.h"
#include "game/rider/trick_component.h"
#include "engine/sys/game_clock.h"
#include "engine/objects/trigger_events.h"
#include "game/rider/physics_control.h"
#include "game/rider/skater_state.h"
#include "game/skate/career_moves.h"
#include "base/core/checked_index.h"
#include "engine/objects/ride_tracker.h"
#include "base/core/checksums.h"
#include "engine/render/coll_obj.h"

namespace skater {

using namespace physics;

namespace {
constexpr float kReflectFactor = 2.0F; // a velocity bounced off a wall: minus twice its normal part
constexpr int kPhaseWallplant = 5;
constexpr float kProbeReach = 3.0F;
constexpr uint32_t kAllBitsSet = 0xFFFFFFFFU; // (text unknown)

constexpr uint32_t kCanWallplant = 0x5310E7B5;          // canwallplant (a tag: a vehicle that may)
constexpr uint32_t kDisallowRewallplant = 0x82135DD7;   // Physics_Disallow_Rewallplant_Duration (ms)
constexpr uint32_t kWallplantDelay = 0x545840C4;        // Physics_Wallplant_Delay (seconds)
constexpr uint32_t kMinWallplantHeight = 0xD5349CC6;    // Physics_Min_Wallplant_Height
constexpr uint32_t kWallplantTrick = 0x5D1F84A7;        // Wallplant_Trick (the trick names that plant)
constexpr uint32_t kLateWallplantFrames = 0x3B389187;   // Physics_late_wallplant_frames
constexpr uint32_t kForwardHeight = 0xD4205C9B;         // Skater_First_Forward_Collision_Height
constexpr uint32_t kForwardLength = 0x20102726;         // Skater_First_Forward_Collision_Length
constexpr uint32_t kMinApproachAngle = 0x8F79CC1C;      // Physics_Wallplant_Min_Approach_Angle (degrees)
constexpr uint32_t kSpeedLoss = 0x09B2D4A3;             // Physics_Wallplant_Speed_Loss
constexpr uint32_t kMinExitSpeed = 0x7CEE396C;          // Physics_Wallplant_Min_Exit_Speed
constexpr uint32_t kWalkingWallplantSpeed = 0x5F768D84; // Physics_Walking_Wallplant_Speed
constexpr uint32_t kVerticalExitSpeed = 0x074957FA;     // Physics_Wallplant_Vertical_Exit_Speed
constexpr uint32_t kDistanceFromWall = 0x024BE8F0;      // Physics_Wallplant_Distance_From_Wall
constexpr uint32_t kWallplant = 0xCF74F6B7;             // Wallplant (an event)
constexpr uint32_t kTriangle = 0x20689278;              // triangle (a button)
constexpr uint32_t kWallRideWindow = 0x5D241B00;        // Wall_Ride_Triangle_Window (seconds)
constexpr uint32_t kWallRideDelay = 0xF0C74EC2;         // Wall_Ride_Delay (seconds)
constexpr uint32_t kWallRideMinSpeed = 0xF0636A67;      // Wall_Ride_Min_Speed
constexpr uint32_t kUpsideDownAngle = 0xAE23E850;       // Wall_Ride_Upside_Down_Angle (degrees)
constexpr uint32_t kMaxIncidentAngle = 0x6AC9F64D;      // Wall_Ride_Max_Incident_Angle (degrees)
constexpr uint32_t kMaxTilt = 0xBFCBB7E8;               // Wall_Ride_Max_Tilt (degrees)
constexpr uint32_t kWallRideRight = 0x51372712;         // WallRideRight (an event)
constexpr uint32_t kWallRideLeft = 0x5DE19C83;          // WallRideLeft (an event)

constexpr float kMinUp = 0.1F;                                 // 0x00645D74
constexpr float kToMilliseconds = 1000.0F;                     // 0x006453C0
constexpr float kUnsignedOffset = 4294967296.0F;               // 0x006453B4
constexpr float kMaxTilt01 = 0.1F;                             // 0x00645D74
constexpr float kBackOff = 24.0F;                              // 0x00645EE8
constexpr float kMinSpeed = 0.01F;                             // 0x0064544C
constexpr float kRadiansPerDegree = 0.0174532924F;             // 0x00645464
constexpr float kRiseScale = 0.15F;                            // 0x0064BD4C
constexpr float kProbe = 6.0F;                                 // (0x40C00000)
constexpr float kWalkReach = 36.0F;                            // (0x42100000)
constexpr float kMinFlatSpeed = 0.0001F;                       // 0x006453D4
constexpr float kFromWall = 0.1F;                              // (0x3DCCCCCD)
constexpr const char* kLateWallplantText = "late wallplant\n"; // "late wallplant\n"



} // namespace

// The trick button `button` pressed now, or within Wall_Ride_Triangle_Window (0x0051ECF0 / 0x0051F6B0 on the
// skater component).
bool SkaterPhysicsModule::button_pressed(uint32_t button)
{
    auto* skater = static_cast<objects::MoveExecutor*>(trick_);
    if (skater->is_key_held(button)) {
        return true;
    }
    const uint32_t window = ftol(maths::X87(skater::career_physics::fetch_float(kWallRideWindow)) * kToMilliseconds);
    return static_cast<objects::MoveExecutor*>(trick_)->find_press(checksums::Name{button}, {.ms = window, .mask = kAllBitsSet});
}

// Moving up the wall: whether there's wall 6 either side of the hit point raised by 0.15 of the upward speed (along
// the wall).
bool SkaterPhysicsModule::wall_above_hit()
{
    maths::Vec4 point = feelers_.feeler.contact_pos();
    const maths::Vec4 normal = feelers_.feeler.surface_dir();
    maths::Vec4 rise = {.x = 0.0F, .y = object_of(this)->vel().y * kRiseScale, .z = 0.0F, .w = 1.0F};
    rise.align_to_plane(normal);
    point += rise;
    const maths::Vec4 end = point - normal * kProbe;
    const maths::Vec4 start = point + normal * kProbe;
    render::ProbeRay feeler(&start, &end);
    return feeler.get_hit_shape(true, false) != 0;
}

// A wall plant trick pressed (Wallplant_Trick's triggers). `marking`: (NOT ORIGINAL, round T1DIFFS2,
// kWallplantPressTestedLast) only a press no trick has used, marked used (1), its window unstretched - THUG.exe's
// 0x004526F0(trick, 1, -1); else THUG2's any press, nothing marked, stretched in slow motion (0x0051FDA0(trick, 0, 0,
// 1)). (Not original: THAW 0x005DB1ED - on the bike square held plants without asking the list, and the list is the
// bike's, bike_Wallplant_Trick.)
bool SkaterPhysicsModule::wallplant_pressed(bool marking)
{
    const bool bike = thaw_bmx::live_now(this);
    script::Array* tricks = script::fetch_list(bike ? thaw_bmx::wallplant_trick_list() : kWallplantTrick);
    if (bike && thaw_bmx::wallplant_by_square(this)) {
        return true;
    }
    const objects::MoveExecutor::TriggerMasks masks =
        marking ? objects::MoveExecutor::TriggerMasks{.mark_flags_ = 1, .mask = kAllBitsSet}
                : objects::MoveExecutor::TriggerMasks{.mark_flags_ = 0, .mask = 0};
    for (uint32_t i = 0; i < tricks->extent(); ++i) {
        script::Struct* trick = tricks->struct_at(i);
        if (static_cast<objects::MoveExecutor*>(trick_)->check_trigger(trick, masks, !marking)) {
            return true;
        }
    }
    return false;
}

// In the air: whether the skater may plant on the wall it hit (false: wall_plant ends there).
bool SkaterPhysicsModule::air_plant_allowed(bool late, bool check_only)
{
    const objects::GameEntity* object = object_of(this);
    if (core::at(object->basis_frame().row, 1).y < kMinUp) {
        return false;
    }
    const int elapsed = static_cast<int>(get_since(wallplant_.time));
    maths::X87 since_plant = elapsed;
    if (elapsed < 0) {
        since_plant += kUnsignedOffset; // (unsigned)
    }
    auto since_plant_float = static_cast<float>(since_plant);
    if (skater::career_physics::fetch_float(kDisallowRewallplant) > since_plant_float) {
        return false;
    }
    auto since_ride = static_cast<float>(frame_clock::game_clock_time_since(wall_.ride_start));
    if (maths::X87(skater::career_physics::fetch_float(kWallplantDelay)) * kToMilliseconds > since_ride) {
        return false;
    }
    if (skater::career_physics::fetch_float(kMinWallplantHeight) > state_->height_above_ground()) {
        return false;
    }
    // Not a steep enough wall: only for a late plant (unless just checking, or it's vert).
    if (!check_only && !(core::any(feelers_.feeler.hit().face_flags_ & render::FaceFlag::kVert)) &&
        maths::x87fn::fabs(feelers_.feeler.surface_dir().y) > kMaxTilt01 && !late) {
        return false;
    }
    // NOT ORIGINAL (round T1DIFFS2): a career whose game tested the press last (kWallplantPressTestedLast) - wall_plant
    // asks after the approach. (A late plant - armed only without kNoLateWallplant - asks here as THUG2.)
    if (!late && !check_only &&
        skater::career_physics::differs(skater::career_physics::EngineDifference::kWallplantPressTestedLast)) {
        return true;
    }
    if (!wallplant_pressed(false)) {
        // (NOT ORIGINAL, round T1DIFFS2: no late window in a career whose game had none - kNoLateWallplant.)
        if (late || skater::career_physics::differs(skater::career_physics::EngineDifference::kNoLateWallplant)) {
            return false;
        }
        // Not yet: a few frames to press it late in (kept: the velocity and position; the skater backed off the
        // wall 24 the way it came).
        late_wallplant_.frames = skater::career_physics::fetch_int(kLateWallplantFrames);
        late_wallplant_.velocity = entity()->vel();
        late_wallplant_.pos = entity()->at_point();
        objects::GameEntity* skater = object_of(this);
        const maths::Vec4& v = skater->vel();
        maths::Vec4 back = {.x = -v.x, .y = 0.0F, .z = -v.z, .w = v.w};
        back.make_unit();
        maths::Vec4& position = skater->at_point();
        const float y = back.y * kBackOff;
        const float z = back.z * kBackOff;
        const float w = back.w * kBackOff;
        position.z = z + position.z;
        position.w = w + position.w;
        position.x = static_cast<float>((maths::X87(back.x) * kBackOff) + position.x);
        position.y = y + position.y;
        return false;
    }
    if (late) {
        // A late plant: back to where the skater was, and the wall looked for again along its move.
        debug::printf(kLateWallplantText);
        entity()->vel() = late_wallplant_.velocity;
        entity()->at_point() = late_wallplant_.pos;
        objects::GameEntity* skater = object_of(this);
        const maths::Vec4& position = skater->at_point();
        const maths::Vec4& old = skater->old_pos();
        maths::Vec4 move = {
            .x = position.x - old.x, .y = position.y - old.y, .z = position.z - old.z, .w = position.w - old.w};
        move.make_unit();
        const maths::X87 height = tuning_float_lookup(kForwardHeight, skater);
        const maths::Vec4& up = core::at(skater->basis_frame().row, 1);
        auto hw = static_cast<float>(height * up.w);
        auto hz = static_cast<float>(height * up.z);
        auto hy = static_cast<float>(height * up.y);
        auto hx = static_cast<float>(height * up.x);
        const maths::Vec4& last = entity()->old_pos();
        maths::Vec4& start = feelers_.probe_start;
        start = {.x = hx + last.x, .y = hy + last.y, .z = hz + last.z, .w = hw + last.w};
        const maths::X87 length = tuning_float_lookup(kForwardLength, object_of(this));
        auto lw = static_cast<float>(move.w * length);
        auto lz = static_cast<float>(move.z * length);
        auto ly = static_cast<float>(move.y * length);
        auto lx = static_cast<float>(length * move.x);
        const maths::Vec4& now = entity()->at_point();
        const maths::X87 w = maths::X87(hw) + now.w; // (left unrounded)
        const float z = hz + now.z;
        const float y = hy + now.y;
        const float x = hx + now.x;
        maths::Vec4& end = feelers_.probe_end;
        end = {.x = x + lx, .y = y + ly, .z = z + lz, .w = static_cast<float>(w + lw)};
        if (!feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
            return false;
        }
    }
    return true;
}

// 0x00507500
bool SkaterPhysicsModule::wall_plant(bool late, bool check_only, bool walking)
{
    // NOT ORIGINAL (rounds GOALFLOW, CAREERMOVES): no wallplant in a ported career whose game had none (career_moves.h;
    // round T1DIFFS2: the air and walking plants only - the vert one and the sticker slap are classes of their own)
    if (!ported_career::move_allowed(ported_career::Move::kWallplant)) {
        return false;
    }
    if (on_vehicle_ != 0U) {
        int allowed = 0;
        if (!object_of(this)->read_int_tag(kCanWallplant, &allowed)) {
            return false;
        }
    }
    if ((model_rotating_ != 0U) || (static_cast<uint8_t>(physics_control_->board_missing()) != 0U)) {
        return false;
    }

    if (!walking) {
        if (!air_plant_allowed(late, check_only)) {
            return false;
        }
    } else {
        // Walking: a feeler 36 the other way from the facing, at the forward collision height.
        objects::GameEntity* object = object_of(this);
        const maths::Vec4& facing = core::at(object->basis_frame().row, 2);
        maths::Vec4 direction = {.x = -facing.x, .y = facing.y, .z = -facing.z, .w = facing.w};
        direction.make_unit();
        const float height = tuning_float_lookup(kForwardHeight, object);
        const maths::Vec4 lift = core::at(object->basis_frame().row, 1) * height;
        feelers_.probe_start = entity()->at_point() + lift;
        const maths::Vec4 reach = direction * kWalkReach;
        const maths::Vec4 base = entity()->at_point() + lift;
        feelers_.probe_end = base + reach;
        if (!feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
            return false;
        }
    }

    if (check_only) {
        return true;
    }
    // The plant: off the wall (its normal flattened; a late plant's saved one) at the approach angle allowed.
    auto speed = static_cast<float>(length_unrounded(entity()->vel()));
    if (speed < kMinSpeed) {
        return false;
    }
    maths::Vec4 heading = entity()->vel() / speed;
    heading.y = 0.0F;
    heading.make_unit();
    maths::Vec4 wall = feelers_.feeler.surface_dir();
    if (late) {
        wall.x = late_wallplant_.wall_normal.x;
        wall.z = late_wallplant_.wall_normal.z;
        wall.w = late_wallplant_.wall_normal.w;
    }
    wall.y = 0.0F;
    wall.make_unit();
    if (!walking) {
        const maths::X87 limit =
            maths::x87fn::sin(maths::X87(skater::career_physics::fetch_float(kMinApproachAngle)) * kRadiansPerDegree);
        const maths::X87 approach = (maths::X87(heading.x) * wall.x) + (maths::X87(heading.z) * wall.z) +
                                (maths::X87(wall.y) * heading.y);
        if (-limit < approach) {
            return false;
        }
    }
    if (entity()->vel().y > 0.0F && (input_->pad_primary().button_wedge().held_down() != 0U) && !wall_above_hit()) {
        return false;
    }
    // NOT ORIGINAL (round T1DIFFS2): the press tested last, an unused one marked used - kWallplantPressTestedLast
    // (THUG.exe 0x00565B3A-0x00565B78). An air plant only (walking and late ones asked before).
    if (!walking && !late && skater::career_physics::differs(skater::career_physics::EngineDifference::kWallplantPressTestedLast) &&
        !wallplant_pressed(true)) {
        return false;
    }
    // (not original: THAW 0x005DBB9E - no sticker slap on the bike; round T1DIFFS2 - nor in a ported career whose game
    // had none, career_moves.h sticker_slap)
    if (!thaw_bmx::live_now(this) && ported_career::move_allowed(ported_career::Move::kStickerSlap)) {
        static_cast<objects::TaggingControlComponent*>(tagging_component_)->slap_sticker(false, walking, late);
    }
    entity()->vel().y = 0.0F;
    trigger_->probe_touches_zone(kSkaterEvents0064bBec, &feelers_.feeler);
    if (physics_control_->flag26() != 0) {
        return true;
    }

    // Bounced off the wall (the speed less Physics_Wallplant_Speed_Loss, at least the minimum exit speed), up at
    // the vertical exit speed.
    objects::GameEntity* object = object_of(this);
    maths::Vec4& velocity = object->vel();
    auto into =
        static_cast<float>((maths::X87(wall.z) * velocity.z) + (maths::X87(wall.y) * velocity.y) +
                           (maths::X87(wall.x) * velocity.x));
    const maths::Vec4 bounce = into * wall;
    if (!walking) {
        velocity -= kReflectFactor * bounce;
        maths::Vec4& v = entity()->vel();
        auto flat = static_cast<float>(maths::x87fn::sqrt((maths::X87(v.x) * v.x) + (maths::X87(v.z) * v.z)));
        if (flat > kMinFlatSpeed) {
            v.y = 0.0F;
            auto reduced = static_cast<float>(flat - maths::X87(skater::career_physics::fetch_float(kSpeedLoss)));
            const float least = skater::career_physics::fetch_float(kMinExitSpeed);
            set_length(entity()->vel(), objects::larger_of(least, reduced));
        } else {
            entity()->vel() = -skater::career_physics::fetch_float(kMinExitSpeed) * heading;
        }
    } else {
        entity()->vel() = wall * skater::career_physics::fetch_float(kWalkingWallplantSpeed);
    }
    entity()->vel().y = skater::career_physics::fetch_float(kVerticalExitSpeed);

    // Riding what was hit (if it's an object still there).
    auto* feeler = &feelers_.feeler;
    if (feeler->hit_object_alive()) {
        const bool riding = ride_->is_riding();
        if (!riding || ride_->ride()->entity().get_pull() != feeler->get_hit_object()) {
            ride_->stop_riding();
            ride_->ride_on(feeler->get_hit_object());
        }
    }
    if (!walking) {
        // Placed Physics_Wallplant_Distance_From_Wall off it (or 0.1 off anything nearer).
        const maths::Vec4& point = feelers_.feeler.contact_pos();
        const maths::Vec4& normal = feelers_.feeler.surface_dir();
        feeler->line().start = point;
        feeler->line().end = point + skater::career_physics::fetch_float(kDistanceFromWall) * normal;
        if (feeler->get_hit_shape(true, false) != 0) {
            entity()->at_point() = point + kFromWall * normal;
        } else {
            entity()->at_point() = feeler->line().end;
        }
    }
    // Upright, facing along the new velocity.
    object = object_of(this);
    maths::Vec4& forward = core::at(object->basis_frame().row, 2);
    forward = object->vel();
    core::at(entity()->basis_frame().row, 2).y = 0.0F;
    core::at(entity()->basis_frame().row, 2).make_unit();
    core::at(entity()->basis_frame().row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 1.0F};
    object = object_of(this);
    core::at(object->basis_frame().row, 0) = maths::cross_vec(core::at(object->basis_frame().row, 1), core::at(object->basis_frame().row, 2));
    ground_.display_matrix = entity()->basis_frame();
    wallplant_.time = get_now();
    object_of(this)->post_own_event(kWallplant, nullptr);
    static_cast<objects::MoveExecutor*>(trick_)->pass_to_trick_objects(feelers_.feeler.hit().object_checksum_);
    set_timed_flag(this, PoseFlag::kNoSecondSpin, 0);
    set_timed_flag(this, PoseFlag::kNoAcidDrop, 0);
    set_timed_flag(this, PoseFlag::kWallplanted, 1);
    physics::change_phase(this, kPhaseWallplant);
    late_wallplant_.frames = 0;
    wall_.plant_end = get_now();
    return true;
}

// 0x00508140
bool SkaterPhysicsModule::start_wall_ride()
{
    if ((on_vehicle_ != 0U) || (feelers_.hit_wall == 0U)) {
        return false;
    }
    // (not original: THAW 0x005D6FAF - on the bike square held starts one too)
    if (!button_pressed(kTriangle) && !(thaw_bmx::live_now(this) && thaw_bmx::wallride_button(this))) {
        return false;
    }
    // Not again within Wall_Ride_Delay of the last ride or plant.
    auto since_ride = static_cast<float>(static_cast<int>(get_since(static_cast<uint32_t>(wall_.ride_start))));
    if (!(maths::X87(skater::career_physics::fetch_float(kWallRideDelay)) * kToMilliseconds < since_ride)) {
        return false;
    }
    // (NOT ORIGINAL, round T1DIFFS2: not after a plant in a career whose game tested only the last ride -
    // kWallrideRightAfterWallplant.)
    if (!skater::career_physics::differs(skater::career_physics::EngineDifference::kWallrideRightAfterWallplant)) {
        auto since_plant = static_cast<float>(static_cast<int>(get_since(static_cast<uint32_t>(wall_.plant_end))));
        if (!(maths::X87(skater::career_physics::fetch_float(kWallRideDelay)) * kToMilliseconds < since_plant)) {
            return false;
        }
    }
    // (NOT ORIGINAL, round T3DIFFS1: no such refusal in a career whose game had none, kWallrideNoWallAboveTest.)
    if (entity()->vel().y > 0.0F &&
        !skater::career_physics::differs(skater::career_physics::EngineDifference::kWallrideNoWallAboveTest) &&
        !wall_above_hit()) {
        return false;
    }
    // Fast enough along the wall, not upside down, not head-on, not tilted too far.
    maths::Vec4& wall = wall_.normal;
    wall = feelers_.feeler.surface_dir();
    maths::Vec4 flat_wall = {.x = wall.x, .y = 0.0F, .z = wall.z, .w = wall.w};
    flat_wall.make_unit();
    objects::GameEntity* object = object_of(this);
    const maths::Vec4& v = object->vel();
    maths::Vec4 heading = {.x = v.x, .y = 0.0F, .z = v.z, .w = v.w};
    heading.make_unit();
    maths::Vec4 along = {.x = v.x, .y = 0.0F, .z = v.z, .w = v.w};
    along.flatten_onto_plane(flat_wall);
    auto speed = static_cast<float>(length_unrounded(along));
    // (NOT ORIGINAL, round T3DIFFS1: any speed in a career whose game read no Wall_Ride_Min_Speed, kWallrideNoMinSpeed.)
    if (!skater::career_physics::differs(skater::career_physics::EngineDifference::kWallrideNoMinSpeed) &&
        skater::career_physics::fetch_float(kWallRideMinSpeed) > speed) {
        return false;
    }
    auto facing = static_cast<float>((maths::X87(heading.x) * flat_wall.x) +
                                     (maths::X87(heading.z) * flat_wall.z) +
                                     (maths::X87(heading.y) * flat_wall.y));
    if (!(-maths::x87fn::sin(maths::X87(skater::career_physics::fetch_float(kUpsideDownAngle)) * kRadiansPerDegree) < wall.y)) {
        return false;
    }
    const float head_on = maths::x87fn::fabs(facing);
    if (!(maths::x87fn::sin(maths::X87(skater::career_physics::fetch_float(kMaxIncidentAngle)) * kRadiansPerDegree) > head_on)) {
        return false;
    }
    object = object_of(this);
    if (!(maths::x87fn::cos(maths::X87(skater::career_physics::fetch_float(kMaxTilt)) * kRadiansPerDegree) <
          core::at(object->basis_frame().row, 1).y)) {
        return false;
    }
    objects::MoveExecutor* skater = trick_;
    if (!skater->trick_objects_on()) {
        skater->set_trick_objects(false);
    }
    remember_floor_probe(&feelers_.feeler);
    trigger_->probe_touches_zone(kSkaterEvents0064bB98, &feelers_.floor_feeler);
    if (physics_control_->flag26() != 0) {
        return false;
    }
    // Nothing in the way along the move (turned along the wall, three times as far).
    const maths::Vec4 hit = feelers_.feeler.contact_pos();
    object = object_of(this);
    maths::Vec4 move = object->at_point() - object->old_pos();
    move.align_to_plane(wall);
    feelers_.probe_start = entity()->at_point();
    feelers_.probe_end = entity()->at_point() + move * kProbeReach;
    if (feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
        return false;
    }
    // On the wall: at the hit, one off it; moving and facing along it, up its normal.
    wall_.ride_start = get_now();
    entity()->at_point() = hit;
    entity()->at_point() += wall;
    entity()->vel().align_to_plane(wall);
    core::at(entity()->basis_frame().row, 2) = entity()->vel();
    core::at(entity()->basis_frame().row, 2).make_unit();
    core::at(entity()->basis_frame().row, 1) = wall;
    object = object_of(this);
    core::at(object->basis_frame().row, 0) = maths::cross_vec(core::at(object->basis_frame().row, 1), core::at(object->basis_frame().row, 2));
    core::at(entity()->basis_frame().row, 0).make_unit();
    ground_.display_matrix = entity()->basis_frame();
    const maths::Vec4& velocity = entity()->vel();
    const maths::X87 side = (maths::X87(wall.x) * velocity.z) + (-maths::X87(wall.z) * velocity.x) +
                        (maths::X87(velocity.y) * 0.0F);
    object_of(this)->post_own_event(side < 0.0 ? kWallRideLeft : kWallRideRight, nullptr);
    physics::change_phase(this, 2);
    start_riding_hit_object();
    late_wallplant_.frames = 0;
    return true;
}

} // namespace skater
