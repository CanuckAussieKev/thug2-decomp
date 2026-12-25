// The skater's core physics component: the frame's update (the state's own update and what runs around it).

#include <cstdint>

#include "base/maths/vec4.h"
#include "engine/objects/entity.h"
#include "game/rider/career_physics.h"
#include "game/rider/collision_events.h"
#include "game/rider/core_fields.h"
#include "game/rider/core_physics.h"
#include "game/rider/jump_log.h"
#include "game/rider/physics_observer.h"
#include "game/rider/rotate_component.h"
#include "game/rider/thaw_bmx.h"
#include "engine/sys/stopwatch.h"
#include "engine/render/probe_ray.h"

namespace skater {

using namespace core_fields;

namespace {

constexpr uint32_t kEnteredAir = 0xF225FE69; // the events sent when +0x4F0 changes (names unknown)
constexpr uint32_t kLeftAir = 0x5E27200A;

} // namespace

// 0x00510830
void SkaterPhysicsModule::tick_frame()
{
    physics_observer::begin_frame(this); // (not original: the physics validation's replayer, devtools/physrec.h)
    frame_.length = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    // NOT ORIGINAL (round CAREERFIX): a career whose game timed its skater by its cheats - slow motion, matrix, sim
    // (career_physics.h kCheatSlomo / kCheatFrameTime); the original's length otherwise
    frame_.length = career_physics::cheat_frame_length(frame_.length, state_of(this) == kAir);
    collision_events::checkpoint(this, "update-start"); // (not original)
    const bool bike = thaw_bmx::live_now(this);         // (not original: THAW's bike, thaw_bmx_physics.cpp)
    if (bike) {
        thaw_bmx::begin_frame(this);
    }
    frame_flags_.landed = 0;
    frame_flags_.began_in_lip = static_cast<uint8_t>(state_of(this) == kLip);
    frame_flags_.began_in_drop = bit_mark(this, PoseFlag::kAcidDrop);
    if ((bit_mark(this, PoseFlag::kCrouched) == 0U) && (input_->pad_primary().pos_x().held_down() != 0U)) {
        set_flag(this, PoseFlag::kCrouched, 1);
    }
    collision_events::note_velocity(this, "cap_in"); // (not original: round TWIN15)
    clamp_skater_speed();
    collision_events::note_velocity(this, "cap_out");   // (not original: round TWIN15)
    collision_events::checkpoint(this, "speed-capped"); // (not original)
    set_flag(this, PoseFlag::kGroundSnapped, 0);
    set_flag(this, PoseFlag::kWallplanted, 0);
    refresh_hit_cache();
    update_model_rotation();

    switch (state_of(this)) {
    case kGround:
        last_ground_.pos = entity()->at_point();
        do_ground_physics();
        try_start_skitch();
        break;
    case kAir:
        do_air_physics();
        note_air_turn("e"); // (NOT ORIGINAL, round TWIN19: the twin's ar= note)
        if (state_of(this) == kGround) {
            frame_flags_.landed = 1;
        }
        break;
    case kWallRide:
        step_wall_ride();
        break;
    case kLip:
        step_coping_move();
        break;
    case kRail:
        step_grind_move();
        break;
    case kWallplant:
        step_wallplant();
        break;
    case kBikeStall: // (not original: THAW's stall state - only THAW's bike gets into it, thaw_bmx.h)
        if (thaw_bmx::is_switched_on()) {
            do_bike_stall_physics();
        }
        break;
    default:
        break;
    }

    collision_events::checkpoint(this, "state-physics"); // (not original)
    // NOT ORIGINAL (round BATCH14): a career whose game turned the skater by a script's Rotate right after the state's
    // update, before its grind test (career_physics.h kTurnsBeforeGrind) - the rotate component's turns stepped here,
    // its own update then skipping them (THUG2 steps them in that component's update, after this one's).
    if (rotate_ != nullptr && (rotate_->flag_bits() & objects::kComponentFlagSuspended) == 0U &&
        career_physics::differs(career_physics::EngineDifference::kTurnsBeforeGrind)) {
        rotate_->step_turns();
    }
    update_speed_override();
    collision_events::checkpoint(this, "after-4FF200"); // (not original)
    try_grind(false);                                   // (inlined in the original)
    collision_events::checkpoint(this, "try-grind");    // (not original)
    // NOT ORIGINAL (round PHYS17): a career whose game ran the skater's exceptions at its object's exception step, right
    // after the rail and lip test (career_physics.h kExceptionsAtObjectStep)
    career_physics::run_skater_exception_step(object_of(this));
    // NOT ORIGINAL (round T3DIFFS1): no free revert in a career whose game had none (career_physics.h kNoFreeRevert)
    if (!career_physics::differs(career_physics::EngineDifference::kNoFreeRevert)) {
        friction_.update_free_revert();
    }
    collision_events::checkpoint(this, "free-revert"); // (not original)
    update_focus_button();
    update_projectiles();
    update_special_time();
    collision_events::checkpoint(this, "update-rest"); // (not original)

    const auto in_air = static_cast<uint8_t>(state_of(this) == kAir && (bit_mark(this, PoseFlag::kVertAir) != 0U) &&
                                             (bit_mark(this, PoseFlag::kAcidDrop) == 0U));
    uint8_t& air_from_jump = vert_air_announced_;
    if (air_from_jump != in_air) {
        air_from_jump = static_cast<uint8_t>(air_from_jump == 0U);
        static_cast<objects::Entity*>(object_of(this))
            ->announce((air_from_jump != 0U) ? kEnteredAir : kLeftAir, nullptr, 0.0F);
    }
    if (state_of(this) != kAir) {
        late_wallplant_.frames = 0;
    }
    if (bike && thaw_bmx::live_now(this)) {
        thaw_bmx::end_frame(this); // (not original: THAW 0x005C9210, the x-up let go)
    }
    render::set_current_cache(nullptr);
    collision_events::end_frame(this); // (not original: [debug] collision_events)
    jump_log::end_frame(this);         // (not original: [debug] jump_log)
}

} // namespace skater
