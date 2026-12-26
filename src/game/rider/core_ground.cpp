// The skater's core physics component: the ground state's update.

#include "base/maths/x87.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <initializer_list>
#include <string>

#include "base/maths/maths.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/objects/ride_tracker.h"
#include "engine/script/param_struct.h"
#include "game/skate/career.h"
#include "game/rider/career_physics.h"
#include "game/rider/collision_events.h"
#include "game/rider/core_fields.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/manual_balance.h"
#include "game/rider/rider.h"
#include "game/rider/skater_state.h"
#include "game/rider/thaw_bmx.h"
#include "game/rider/trick_component.h"
#include "game/skate/skate_module.h"
#include "game/rider/balance_trick.h"
#include "game/rider/skater_sound.h"
#include "base/core/checked_index.h"
#include "game/online/net_game_state.h"
#include "engine/render/coll_obj.h"

namespace skater {

using namespace core_fields;

namespace {
constexpr float kBarelyMovingSpeed = 0.00001F; // (THPS3.exe 0x0058E9D8: kGroundBackwardsUndoesTurn)
constexpr float kStepSlack = 0.1F;

// (not original: round TWINTH8 - the twin's wa= note's hit object, as 8 hex digits)
std::string hit_object_text(uint32_t name)
{
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "%08x", name);
    return text.data();
}

constexpr uint32_t kGroundGravity = 0x6618A713;    // Physics_Ground_Gravity
constexpr uint32_t kSkitchSpeedMatch = 0xDEF25B34; // skitch_speed_match
constexpr uint32_t kSkitch = 0x3506CE64;           // skitch (the balance trick's kind)
constexpr uint32_t kManual = 0xEF24413B;           // Manual
constexpr uint32_t kNoseManual = 0x0AC90769;       // (another manual kind)
constexpr uint32_t kPerfectSkitch = 0x69A1CE96;    // CHEAT_PERFECT_SKITCH
constexpr uint32_t kPerfectManual = 0xB38341C9;    // CHEAT_PERFECT_MANUAL

constexpr float kDegreesPerRadian = 57.2957764F; // 0x00645468
constexpr float kFullTurn = 360.0F;              // 0x00645EA8
constexpr float kMoving = 0.001F;                // 0x006461D8
constexpr float kSkitchFeelUp = 36.0F;           // 0x0064B9CC
constexpr float kSkitchFeelDown = 200.0F;        // 0x0064BDB0

objects::RiderStoryProgress* get_career() { return modules::Skate::sole()->career().get(); }

// A cheat that keeps a balance trick perfect: its global flag set, the balance's lean and its speed zeroed.
void perfect_cheat(uint32_t cheat, objects::Balance& balance)
{
    if (!get_career()->is_code_on(cheat)) {
        return;
    }
    get_career()->set_global_flag(script::fetch_int_value(cheat));
    balance.set_lean(0.0F);
    balance.set_lean_speed(0.0F);
    online::net_game_state().set_cheat_flag(true);
}

} // namespace

// 0x0050EE70
void SkaterPhysicsModule::do_ground_physics()
{
    for (PoseFlag flag : {PoseFlag::kLeftVert, PoseFlag::kVertAir, PoseFlag::kVertWall, PoseFlag::kAcidDrop,
                          PoseFlag::kFromAcidDrop, PoseFlag::kRecoverInAir, PoseFlag::kNoAcidDrop}) {
        set_flag(this, flag, 0);
    }
    rail_.node = nullptr;
    rail_.last_script = 0;
    wallplant_.vert_planted = 0;
    transfer_blocked_ = 0;
    model_rotation_.flip_spin_started = 0;
    late_wallplant_.frames = 0;

    // The heading (+0x348, degrees round from the facing).
    objects::GameEntity* object = object_of(this);
    const maths::X87 heading = maths::X87(maths::fast_a_cos(core::at(object->basis_frame().row, 2).x)) * kDegreesPerRadian;
    last_ground_.heading = static_cast<float>(heading);
    if (core::at(object->basis_frame().row, 2).z < 0.0F) {
        last_ground_.heading = static_cast<float>(kFullTurn - heading);
    }
    if (thaw_bmx::live_now(
            this)) { // (not original: THAW 0x005E4579, the time on vert ground noted - thaw_bmx_physics.cpp)
        thaw_bmx::note_vert_ground(this);
    }
    // Moving: the velocity turned into the ground's plane.
    // (NOT ORIGINAL, round TWINTH13: at any speed in a career whose game aligned it always - career_physics.h
    // kAlignVelocityAtAnySpeed)
    if (length_of(object->vel()) > kMoving ||
        skater::career_physics::differs(skater::career_physics::EngineDifference::kAlignVelocityAtAnySpeed)) {
        collision_events::note_velocity(this, "align_in"); // (not original: round TWIN15)
        object->vel().align_to_plane(ground_.floor_normal);
        collision_events::note_velocity(this, "aligned"); // (not original: round TWIN15)
    }
    // Gravity along the ground (+0x360's instead going up while +0x350 is set).
    maths::Vec4 gravity = {.x = 0.0F, .y = tuning_float_lookup(kGroundGravity, object_of(this)), .z = 0.0F, .w = 1.0F};
    if (!(limits_.time == 0.0F) && entity()->vel().y > 0.0F) {
        gravity = {.x = 0.0F, .y = limits_.gravity, .z = 0.0F, .w = 1.0F};
    }
    gravity.flatten_onto_plane(ground_.floor_normal);
    if (collision_events::get_on()) { // (not original: round TWIN15 - the twin's gg= note)
        collision_events::note_step_field(this, "gg",
                                          "g:" + collision_events::bits_text(gravity) +
                                              ";n:" + collision_events::bits_text(ground_.floor_normal));
    }
    const bool bike = thaw_bmx::live_now(this); // (not original: THAW's bike branches, thaw_bmx_physics.cpp)
    if (bike) {
        thaw_bmx::get_on_ground(this);
    }
    if (!bike || thaw_bmx::ground_gravity_applies(this, gravity)) {
        const float frame_length = frame_.length;
        maths::Vec4& v = entity()->vel();
        const float gy = gravity.y * frame_length;
        const float gz = gravity.z * frame_length;
        const float gw = gravity.w * frame_length;
        v.x = static_cast<float>((maths::X87(gravity.x) * frame_length) + v.x);
        v.y = gy + v.y;
        v.z = gz + v.z;
        v.w = gw + v.w;
    }

    collision_events::checkpoint(this, "ground-gravity"); // (not original)
    // The balance trick.
    tick_balance_trick(bike);
    collision_events::checkpoint(this, "gravity"); // (not original: after the balance trick - the push or brake)
    collision_events::note_velocity(this, "gravity"); // (not original: round TWIN15)
    apply_ground_friction();
    collision_events::note_velocity(this, "fric"); // (not original: round TWINTH14)
    check_side_feelers();
    collision_events::note_velocity(this, "fsf"); // (not original: round TWIN15)
    collision_events::checkpoint(this, "friction-side-feelers"); // (not original)

    // The move this frame - skitching, none of its own: the skitched object's velocity (scaled), 0x00501DB0.
    maths::Vec4 step{};
    {
        const float frame_length = frame_.length;
        const maths::Vec4& v = entity()->vel();
        step = {.x = frame_length * v.x, .y = frame_length * v.y, .z = frame_length * v.z, .w = frame_length * v.w};
    }
    if (bit_mark(this, PoseFlag::kSkitching) != 0U) {
        const objects::RideTracker* tracker = get_tracker(this);
        if (tracker && tracker->entity().get_pull()) {
            void* skitched = tracker->entity().get_pull();
            const float match = skater::career_physics::fetch_float(kSkitchSpeedMatch);
            const maths::Vec4& theirs = static_cast<objects::GameEntity*>(skitched)->vel();
            entity()->vel() = {.x = match * theirs.x, .y = match * theirs.y, .z = match * theirs.z, .w = match * theirs.w};
        }
        step = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        get_skitch();
        if (collision_events::get_on()) { // (not original: round TWIN16 - the twin's sk= note, the position after it)
            collision_events::note_step_field(this, "sk", "pos:" + collision_events::bits_text(entity()->at_point()));
        }
    }
    // Carried by what the skater rides on (not while skitching - that's the ride).
    if (objects::RideTracker* tracker = get_tracker(this)) {
        if (!tracker->entity().get_pull() || !tracker->tick_frame(&entity()->at_point())) {
            stop_riding(this);
        } else if (bit_mark(this, PoseFlag::kSkitching) == 0U) {
            objects::GameEntity* skater = object_of(this);
            skater->at_point() += get_tracker(this)->carried();
            entity()->old_pos() = entity()->at_point();
            frame_.safe_pos = entity()->at_point();
            if (get_tracker(this)->turned()) {
                maths::Mat4& basis = entity()->basis_frame();
                maths::matrix_multiply(&basis, &basis, &get_tracker(this)->turn());
                maths::matrix_multiply(&ground_.display_matrix, &ground_.display_matrix, &get_tracker(this)->turn());
            }
        }
    }

    move_on_ground(step);
    collision_events::checkpoint(this, "moved"); // (not original)
    // (NOT ORIGINAL, round PHYS7: a career whose game went on to the update's end when the ground ended -
    // career_physics.h kGroundStepRunsOn)
    if (state_of(this) != kGround &&
        !skater::career_physics::differs(skater::career_physics::EngineDifference::kGroundStepRunsOn)) {
        return;
    }

    // Still on the ground (or, kGroundStepRunsOn, just off it).
    if (powerslide_ == 0U) {
        turn_on_ground();
    }
    if (bike && state_of(this) == kGround) {
        thaw_bmx::manual_pitch(this);             // (not original: THAW 0x005E54BA)
    }
    collision_events::checkpoint(this, "turned"); // (not original)
    if (lock_velocity_ == 0U) {
        // NOT ORIGINAL (round PHYS10): a career whose game undid the frame's turn when rolling backwards
        // (career_physics.h kGroundBackwardsUndoesTurn)
        if (skater::career_physics::differs(skater::career_physics::EngineDifference::kGroundBackwardsUndoesTurn)) {
            undo_turn_if_backwards();
        }
        get_along_facing(&entity()->vel());
    }
    collision_events::checkpoint(this, "along-facing-4FF590"); // (not original)
    collision_events::note_velocity(this, "along");             // (not original: round TWINTH13)
    if (bit_mark(this, PoseFlag::kSkitching) == 0U) {
        test_lateral_hits();
        lean_push_off_wall();
    }
    collision_events::note_velocity(this, "side"); // (not original: round TWINTH13)
    collision_events::checkpoint(this, "side-collisions"); // (not original)
    // (not original: THAW 0x005CCDD0 returns at once on the bike: rolling backwards faster
    // than Skater_Flip_Speed (1) the skater is turned round to ride fakie, the bike isn't - it rolls on backwards in
    // THAW's backwards balance, bike_backwards_balance_trick)
    if ((lock_velocity_ == 0U) && !bike) {
        turn_round_if_backwards();
    }
    collision_events::checkpoint(this, "turn-round-4FF920"); // (not original)
    if (jump_released()) {
        start_vert_air();
        set_flag(this, PoseFlag::kLeftVert, 1);
        set_flag(this, PoseFlag::kJumped, 1);
    }
    static_cast<objects::MoveExecutor*>(trick_)->pass_to_trick_objects(feelers_.floor_feeler.hit().object_checksum_);
    queued_spin_ = 0.0F;
}

// NOT ORIGINAL (round PHYS10) - career_physics.h kGroundBackwardsUndoesTurn (THPS3.exe 0x0049E5E0): moving (faster than
// 0.00001) with the velocity, made unit, pointing against the facing - both matrices back to the display matrix the
// update began with.
void SkaterPhysicsModule::undo_turn_if_backwards()
{
    const maths::Vec4& v = entity()->vel();
    const maths::X87 length = physics::length_unrounded(v);
    if (!(length > kBarelyMovingSpeed)) {
        return;
    }
    const maths::X87 inverse = 1.0 / length;
    const auto x = static_cast<float>(inverse * v.x);
    const auto y = static_cast<float>(inverse * v.y);
    const auto z = static_cast<float>(inverse * v.z);
    const maths::Vec4& facing = core::at(entity()->basis_frame().row, 2);
    const maths::X87 along = ((maths::X87(facing.z) * z) + (maths::X87(facing.y) * y)) + (maths::X87(facing.x) * x);
    if (!(along < 0.0)) {
        return;
    }
    ground_.display_matrix = skater::career_physics::update_start_display();
    entity()->basis_frame() = ground_.display_matrix;
}

// (Part of 0x0050EE70) The balance trick: none - braking or pushing off; a skitch; a manual.
void SkaterPhysicsModule::tick_balance_trick(bool bike)
{
    crouch_stats_ = 0;
    const uint32_t kind = balance_->trick();
    if (kind == 0) {
        if (bike ? thaw_bmx::should_brake(this) : should_brake()) {
            get_brake();
        } else {
            friction_.braking = 0;
            if (bike ? thaw_bmx::can_kick(this) && thaw_bmx::may_accelerate(this) : can_push_off()) {
                push_off();
            }
        }
    } else if (kind == kSkitch) {
        balance_->skitch().tick_frame();
        perfect_cheat(kPerfectSkitch, balance_->skitch());
    } else if (kind == kNoseManual || kind == kManual) {
        // (NOT ORIGINAL, round T3DIFFS1: left as it was in a career whose game did so, kManualKeepsBraking.)
        if (!skater::career_physics::differs(skater::career_physics::EngineDifference::kManualKeepsBraking)) {
            friction_.braking = 0;
        }
        if (motoskateboard_ != 0U) {
            crouch_stats_ = 1;
            if (can_push_off()) {
                push_off();
            }
        }
        balance_->manual().tick_frame();
        static_cast<objects::MoveExecutor*>(trick_)->set_trick_objects(true);
        perfect_cheat(kPerfectManual, balance_->manual());
    }
}

// (Part of 0x0050EE70) The move along the ground: the step, then kept to the ground (skitching: a feeler down the
// up for the terrain under the skater). Stopped short of the step (on the ground, the first time): the rest of the
// step once more, along the velocity.
void SkaterPhysicsModule::move_on_ground(maths::Vec4 step)
{
    bool again = false;
    for (;;) {
        maths::Vec4& skater_position = entity()->at_point();
        const maths::Vec4 before = skater_position; // (x, y, z used)
        skater_position.x = step.x + skater_position.x;
        skater_position.y = step.y + skater_position.y;
        skater_position.z = step.z + skater_position.z;
        skater_position.w = step.w + skater_position.w;
        if (bit_mark(this, PoseFlag::kSkitching) == 0U) {
            // (not original: round TWIN14 - the twin's wa= note, the position before and after as float bits)
            const bool noting = collision_events::get_on();
            const maths::Vec4 entry = skater_position;
            const bool hit = check_wall_ahead();
            if (noting) {
                using collision_events::bits_text;
                // (round TWINTH15: the hit's fields only when the feeler hit - else an earlier feeler's leftovers)
                collision_events::note_step_field(
                    this, "wa",
                    "pos:" + bits_text(entry) + ">" + bits_text(entity()->at_point()) +
                        ";start:" + bits_text(feelers_.probe_start) + ";end:" + bits_text(feelers_.probe_end) +
                        (hit ? ";hit:1;hit_at:" + bits_text(feelers_.feeler.contact_pos()) +
                                   ";hit_n:" + bits_text(feelers_.feeler.surface_dir()) +
                                   ";skatable:" + std::to_string(static_cast<unsigned>(feelers_.hit_skatable)) +
                                   // (round TWINTH8: the hit object's name - 0 for the level's own collision - ours' alone)
                                   ";obj:" + hit_object_text(feelers_.feeler.hit().object_checksum_)
                             : std::string(";hit:0")));
            }
        }
        collision_events::checkpoint(this, "wall-ahead-check"); // (not original)
        // (NOT ORIGINAL, round T4DIFFS1: a career whose game kept the skitching skater to the ground - the ground check
        // once he's settled at the tow point, nothing while he's drawn to a new one; career_physics.h
        // kSkitchKeepsToGround.)
        const bool skitch_ground =
            skater::career_physics::differs(skater::career_physics::EngineDifference::kSkitchKeepsToGround);
        if (bit_mark(this, PoseFlag::kSkitching) != 0U && skitch_ground) {
            if (skitch_moving_ == 0U) {
                check_for_ground();
            }
        } else if (bit_mark(this, PoseFlag::kSkitching) != 0U) {
            // Skitching: a feeler from 36 above to 200 below, along the up, for the ground's terrain.
            const objects::GameEntity* object = object_of(this);
            const maths::Vec4& up = core::at(object->basis_frame().row, 1);
            const maths::Vec4& position = object->at_point();
            const float up_y = up.y * kSkitchFeelUp;
            const float up_z = up.z * kSkitchFeelUp;
            const float up_w = up.w * kSkitchFeelUp;
            maths::Vec4& start = feelers_.feeler.line().start; // (the feeler's own line)
            maths::Vec4& end = feelers_.feeler.line().end;
            start.z = up_z + position.z;
            start.w = up_w + position.w;
            start.x = static_cast<float>((maths::X87(up.x) * kSkitchFeelUp) + position.x);
            start.y = up_y + position.y;
            const float down_y = up.y * kSkitchFeelDown;
            const float down_z = up.z * kSkitchFeelDown;
            const float down_w = up.w * kSkitchFeelDown;
            end.z = position.z - down_z;
            end.w = position.w - down_w;
            end.x = static_cast<float>(position.x - (maths::X87(up.x) * kSkitchFeelDown));
            end.y = position.y - down_y;
            if (get_feel(this, render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
                const uint8_t terrain = feelers_.feeler.hit().terrain;
                state_->set_surface_kind(terrain);
                sound_->set_surface_type(terrain);
            }
        } else {
            check_for_ground();
        }
        collision_events::checkpoint(this, "ground-check"); // (not original)
        // How far it got against the step.
        const maths::Vec4& now = entity()->at_point();
        const maths::X87 dx = maths::X87(now.x) - before.x;
        const maths::X87 dy = maths::X87(now.y) - before.y;
        const maths::X87 dz = maths::X87(now.z) - before.z;
        const maths::X87 moved = maths::x87fn::sqrt(((dx * dx) + (dz * dz)) + (dy * dy));
        auto step_length = static_cast<float>(
            maths::x87fn::sqrt(((maths::X87(step.z) * step.z) + (maths::X87(step.y) * step.y)) +
                      (maths::X87(step.x) * step.x)));
        if (again || state_of(this) != kGround || !(moved < maths::X87(step_length) - kStepSlack)) {
            return;
        }
        // The rest: along the velocity (x, y the unrounded unit vector, z rounded), the step's length, scaled by
        // what's left of it.
        const maths::Vec4& v = entity()->vel();
        maths::X87 vx = v.x;
        maths::X87 vy = v.y;
        float vz = v.z;
        const float vw = v.w;
        const maths::X87 length = maths::x87fn::sqrt(((maths::X87(vz) * vz) + (vy * vy)) + (vx * vx));
        if (length > 0.0) {
            const maths::X87 inverse = 1.0 / length;
            vx *= inverse;
            vy *= inverse;
            vz = static_cast<float>(vz * inverse);
        }
        again = true;
        auto sx = static_cast<float>(vx * step_length);
        const maths::X87 sy = vy * step_length;
        const maths::X87 sz = maths::X87(vz) * step_length;
        const float sw = vw * step_length;
        const maths::X87 left = 1.0 - (moved / step_length);
        auto left_rounded = static_cast<float>(left);
        step.x = static_cast<float>(left * sx);
        step.y = static_cast<float>(sy * left_rounded);
        step.z = static_cast<float>(sz * left_rounded);
        step.w = sw * left_rounded;
    }
}

} // namespace skater
