// The skater's speed: the speed limits, braking, the friction on the ground, a ride's velocity.
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include <cmath>
#include <cstdint>

#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/movable_contact.h"
#include "engine/script/param_struct.h"
#include "game/rider/career_physics.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/thaw_bmx.h"
#include "game/rider/skater_state.h"
#include "engine/objects/ride_tracker.h"

namespace skater {

using namespace physics;

namespace {

constexpr uint32_t kMaxMaxSpeedStat = 0xCC5F87AA;   // Skater_Max_Max_Speed_Stat
constexpr uint32_t kMaxSpeedStat = 0x2EACDDB3;      // Skater_Max_Speed_Stat
constexpr uint32_t kHeavyAirFriction = 0x850EB87A;  // Physics_Heavy_Air_Friction
constexpr uint32_t kCoastDrag = 0x78F80EC4;         // Physics_Rolling_Friction
constexpr uint32_t kBrakeAcceleration = 0xE5D73F6F; // Physics_Brake_Acceleration

// The length of (x, y, z) as the original works it out: (x * x + y * y) + z * z, rounded to a float.
float speed_of(const maths::Vec4& v)
{
    const maths::X87 x = v.x;
    const maths::X87 y = v.y;
    const maths::X87 z = v.z;
    return static_cast<float>(maths::x87fn::sqrt((x * x) + (y * y) + (z * z)));
}


} // namespace

// 0x00501850
void SkaterPhysicsModule::clamp_skater_speed()
{
    objects::GameEntity* object = object_of(this);
    maths::Vec4& velocity = object->vel();
    // (The horizontal speed: y out of it while it's measured and limited.) NOT ORIGINAL (round PHYSDIFF): in a career
    // whose game measured the whole velocity (career_physics.h kSpeedCapWholeVelocity), y only out of it in vert air.
    const float upward = velocity.y;
    const bool horizontal = !skater::career_physics::differs(skater::career_physics::EngineDifference::kSpeedCapWholeVelocity) ||
                            state_->flag(PoseFlag::kVertAir).on != 0U;
    if (horizontal) {
        velocity.y = 0.0F;
    }
    float speed = speed_of(velocity);
    auto max_max = static_cast<float>(stat_value(object, kMaxMaxSpeedStat));
    auto max = static_cast<float>(stat_value(object, kMaxSpeedStat));
    // Not original: THAW 0x005CA8F0 - on the bike, faster for a while after vert ground (thaw_bmx_physics.cpp).
    bool heavy_friction = true;
    if (thaw_bmx::live_now(this)) {
        heavy_friction = thaw_bmx::vert_speed_allowance(this, &max_max);
    }
    float& timer = limits_.time;
    if (timer != 0.0F) {
        if (timer != -1.0F && timer != -kTimerForLevel) { // (-1: for good; -2: for the level)
            const maths::X87 left = maths::X87(timer) - frame_.length;
            timer = static_cast<float>(left);
            if (left < 0.0) {
                limits_.time = 0.0F;
            }
        }
        max_max = limits_.max_max;
        max = limits_.max;
    }
    if (speed > max_max) {
        speed = max_max;
        set_length(entity()->vel(), max_max);
    }
    object = object_of(this);
    if (speed > max && heavy_friction) {
        apply_friction((skater::career_physics::fetch_float(kHeavyAirFriction)));
    }
    if (horizontal) {
        entity()->vel().y = upward;
    }

    float& rolling = friction_.special_time;
    if (rolling != 0.0F) {
        const maths::X87 left = maths::X87(rolling) - frame_.length;
        rolling = static_cast<float>(left);
        if (left <= 0.0) {
            friction_.special_time = 0.0F;
            friction_.rolling = tuning_float_lookup(kCoastDrag, object);
        }
    }
}

// 0x005019E0
void SkaterPhysicsModule::get_brake()
{
    if (thaw_bmx::live_now(this)) { // (not original: THAW's bike brakes, thaw_bmx_physics.cpp)
        thaw_bmx::get_brake(this);
        return;
    }
    friction_.braking = 1;
    if (may_turn_on_slope()) { // (turning on the slope instead)
        friction_.braking = 0;
        return;
    }
    objects::GameEntity* object = object_of(this);
    const float speed = speed_of(object->vel());
    const maths::X87 slowing = maths::X87(tuning_float_lookup(kBrakeAcceleration, object)) * frame_.length;
    if (slowing + slowing > speed) {
        // Less than two frames' worth left: stopped.
        entity()->vel() = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        return;
    }
    maths::Vec4 slow = entity()->vel();
    set_length(slow, static_cast<float>(
                         -(maths::X87(tuning_float_lookup(kBrakeAcceleration, object)) * frame_.length)));
    maths::Vec4& velocity = entity()->vel();
    velocity.x = slow.x + velocity.x;
    velocity.y = slow.y + velocity.y;
    velocity.z = slow.z + velocity.z;
    velocity.w = slow.w + velocity.w;
}

// 0x00506DF0
void SkaterPhysicsModule::apply_ground_friction()
{
    objects::GameEntity* object = object_of(this);
    // (Not original: THAW 0x005D46C0 - on the bike the friction always applies.)
    if ((auto_kick_ == 0U) && (state_->flag(PoseFlag::kBailing).on == 0U) &&
        friction_.rolling == tuning_float_lookup(kCoastDrag, object) && !thaw_bmx::live_now(this)) {
        return;
    }
    apply_stance_friction(); // (the friction: crouched or standing)
    if (turn_down_slope()) { // (turned down the slope)
        return;
    }
    apply_wheel_drag(); // (the rolling friction)
}

// 0x005021D0
void SkaterPhysicsModule::start_riding_hit_object()
{
    if (state_->flag(PoseFlag::kSkitching).on != 0U) {
        return;
    }
    objects::MovingSurfaceModule* ride = ride_;
    if (!ride->start_riding(&feelers_.feeler)) {
        return;
    }
    const objects::GameEntity* ride_object = ride_->ride()->entity().get_pull();
    const maths::Vec4& ride_velocity = ride_object->vel();
    maths::Vec4& velocity = entity()->vel();
    velocity.x -= ride_velocity.x;
    velocity.y -= ride_velocity.y;
    velocity.z -= ride_velocity.z;
    velocity.w -= ride_velocity.w;
}

} // namespace skater
