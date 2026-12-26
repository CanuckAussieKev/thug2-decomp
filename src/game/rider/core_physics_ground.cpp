// The skater core physics component: friction, braking and pushing off, the ground's normal and going up vert
// (0x004FE1F0-0x004FEE0B).
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include <cmath>
#include <cstdint>

#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/walk_lerp.h"
#include "engine/script/param_struct.h"
#include "game/rider/career_physics.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/collision_events.h"
#include "game/rider/rider.h"
#include "game/park_editing/park_editor.h"
#include "game/rider/skater_state.h"
#include "base/core/checked_index.h"

namespace skater {

using namespace physics;

namespace {
constexpr float kVertStep = 6.0F;

// Physics values, stats and script values (names not recovered unless given).
constexpr uint32_t kSlopeTurnSpeed = 0x62A1FA03;
constexpr uint32_t kSlopeTurnNormal = 0xC3527EF2;
constexpr uint32_t kPushSpeedCrouched = 0x92E0247C;
constexpr uint32_t kKickoffSpeed = 0x4610C2E3;
constexpr uint32_t kPushCrouched = 0x3D24128E;
constexpr uint32_t kPush = 0x5F9B864D;
constexpr uint32_t kFrictionCrouched = 0xBED96EDA;
constexpr uint32_t kFriction = 0x1A78B6FC;
constexpr uint32_t kNormalBlendRate = 0xD8120182;
constexpr uint32_t kVertPushOut = 0x78384871;
constexpr uint32_t kOff = 0xD443A2BC; // Off

// The game's constants.
constexpr float kBarelyMovingSquared = 0.00001F; // 0x006453B8
constexpr float kFramesPerSecond = 60.0F;        // 0x00645EA0
constexpr float kSlow = 50.0F;                   // 0x006463CC
constexpr float kLockedSlow = 0.5F;              // 0x006453BC
constexpr float kStill = 0.0001F;                // 0x006453D4
constexpr float kNormalFeeler = 72.0F;           // 0x00646244
constexpr float kFlat = 0.001F;                  // 0x006461D8

// The state component's flags.

// The pad's buttons (offsets into the input component).

maths::X87 speed_of(const maths::Vec4& v) { return length_unrounded(v); }

// (round TWIN15) A squared length summed x, y, z and stored as a float, as THUG.exe's friction works it.
float squared_xyz(const maths::Vec4& v)
{
    return static_cast<float>(((maths::X87(v.x) * v.x) + (maths::X87(v.y) * v.y)) + (maths::X87(v.z) * v.z));
}

// NOT ORIGINAL (round TWIN15) - apply_friction as THUG.exe 0x0055D100 works it (career_physics.h kFrictionRateFirst):
// the squared length stored; nothing below 0.00001; the slowing (the friction x 60.0, x the frame, x the squared length)
// stored; a copy of the velocity set to that length (Vec4::set_length - THUG.exe 0x00434480 under VectorSums::kXyz);
// its squared length stored; to rest (w 1) when it is longer than the velocity's, else the velocity less it.
void apply_friction_rate_first(maths::Vec4& velocity, float frame_length, float friction)
{
    const float length_squared = squared_xyz(velocity);
    if (length_squared < kBarelyMovingSquared) {
        return;
    }
    const auto slowing = static_cast<float>(
        maths::X87(length_squared) * (maths::X87(frame_length) * (maths::X87(friction) * kFramesPerSecond)));
    maths::Vec4 change = velocity;
    change.set_length(slowing);
    if (squared_xyz(change) > length_squared) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    velocity.x = static_cast<float>(maths::X87(velocity.x) - change.x);
    velocity.y = static_cast<float>(maths::X87(velocity.y) - change.y);
    velocity.z = static_cast<float>(maths::X87(velocity.z) - change.z);
    velocity.w = static_cast<float>(maths::X87(velocity.w) - change.w);
}

// NOT ORIGINAL (round TWIN15) - apply_wheel_drag as THUG.exe 0x0055D860 works it (kFrictionRateFirst): the length (its
// square summed x, y, z) stored; slower than 0.0001 to rest (w 1); the scale (the rolling friction x 60.0, x the frame,
// over the length) stored; the change (x, y, z, w each times it) stored, its squared length stored; to rest when that
// is longer than the length squared, else the velocity less the change.
void apply_wheel_drag_rate_first(maths::Vec4& velocity, float frame_length, float rolling)
{
    const auto speed = static_cast<float>(maths::x87fn::sqrt(maths::X87(squared_xyz(velocity))));
    if (speed < kStill) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    const auto scale =
        static_cast<float>((maths::X87(rolling) * kFramesPerSecond * frame_length) / maths::X87(speed));
    const maths::Vec4 change = {.x = static_cast<float>(maths::X87(scale) * velocity.x),
                                .y = static_cast<float>(maths::X87(velocity.y) * scale),
                                .z = static_cast<float>(maths::X87(scale) * velocity.z),
                                .w = static_cast<float>(maths::X87(scale) * velocity.w)};
    const maths::X87 change_squared = squared_xyz(change);
    const maths::X87 speed_squared = maths::X87(speed) * speed;
    if (change_squared > speed_squared) { // (a NaN takes the change off, as 0x0055D950-0x0055D959's test)
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    velocity.x = static_cast<float>(maths::X87(velocity.x) - change.x);
    velocity.y = static_cast<float>(maths::X87(velocity.y) - change.y);
    velocity.z = static_cast<float>(maths::X87(velocity.z) - change.z);
    velocity.w = static_cast<float>(maths::X87(velocity.w) - change.w);
}

// NOT ORIGINAL (round TWINTH13) - apply_friction as THPS3.exe 0x0049E150 works it (career_physics.h
// kFrictionAlongDirection; its callers the speed cap's heavy air friction 0x0049E35B and the stance friction 0x0049E3BC):
// the squared length summed x, y, z and stored; nothing at or below 0.00001; the length summed z, x, y; the change the
// velocity times (the squared length / the length) - y and z stored, x and w left as they are, w unscaled - then times
// (friction x frame) x 60.0, stored; the velocity less it. Never brought to rest (no test of the change's length).
void apply_friction_along_direction(maths::Vec4& velocity, float frame_length, float friction)
{
    const maths::X87 x = velocity.x;
    const maths::X87 y = velocity.y;
    const maths::X87 z = velocity.z;
    const auto squared = static_cast<float>(((x * x) + (y * y)) + (z * z));
    if (!(squared > kBarelyMovingSquared)) { // (0x0058E9D8, the same 0.00001)
        return;
    }
    const maths::X87 length = maths::x87fn::sqrt(((z * z) + (x * x)) + (y * y));
    maths::X87 change_x = x;
    float change_y = velocity.y;
    float change_z = velocity.z;
    if (length > 0.0) {
        const maths::X87 scale = maths::X87(squared) / length;
        change_x = x * scale;
        change_y = static_cast<float>(y * scale);
        change_z = static_cast<float>(z * scale);
    }
    const auto rate = static_cast<float>((maths::X87(friction) * frame_length) * kFramesPerSecond);
    const maths::X87 rated_x = change_x * rate;
    const maths::X87 rated_y = maths::X87(rate) * change_y;
    const auto rated_z = static_cast<float>(maths::X87(change_z) * rate);
    const auto rated_w = static_cast<float>(maths::X87(velocity.w) * rate);
    velocity.x = static_cast<float>(x - rated_x);
    velocity.y = static_cast<float>(y - rated_y);
    velocity.z = static_cast<float>(z - rated_z);
    velocity.w = static_cast<float>(maths::X87(velocity.w) - rated_w);
}

// NOT ORIGINAL (round TWINTH13) - apply_wheel_drag as THPS3.exe 0x0049E410 works it (kFrictionAlongDirection; called by
// 0x0049E550 with the rolling friction and the frame x 60.0, stored): to rest (0, 0, 0, 1 - 0x0049E533) at or below
// 0.0001 (the length summed x, y, z); else the change the velocity made unit (x, y, z each stored; w as it is) times
// rolling friction x (frame x 60), each stored - and to rest when any of the change's x, y, z is larger than the
// velocity's (by its absolute value), else the velocity less it (w too). (Round TWINTH14: both tests go to 0x0049E533,
// the rest; TWINTH13 had read it as the return - THPS3 foun's K 1856, 12.8 -> 0.268 where ours kept 12.8.)
void apply_wheel_drag_along_direction(maths::Vec4& velocity, float frame_length, float rolling)
{
    maths::Vec4 change = velocity;
    const maths::X87 length = maths::x87fn::sqrt(((maths::X87(change.x) * change.x) + (maths::X87(change.y) * change.y)) +
                                                 (maths::X87(change.z) * change.z));
    if (!(length > kStill)) { // (0x0058E9C0, the same 0.0001)
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    const auto frame_scaled = static_cast<float>(maths::X87(frame_length) * kFramesPerSecond);
    const maths::X87 inverse = 1.0 / length;
    change.x = static_cast<float>(maths::X87(change.x) * inverse);
    change.y = static_cast<float>(maths::X87(change.y) * inverse);
    change.z = static_cast<float>(inverse * change.z);
    const maths::X87 rate = maths::X87(rolling) * frame_scaled;
    change.x = static_cast<float>(maths::X87(change.x) * rate);
    change.y = static_cast<float>(maths::X87(change.y) * rate);
    change.z = static_cast<float>(maths::X87(change.z) * rate);
    change.w = static_cast<float>(maths::X87(change.w) * rate);
    // (0x0049E4C1-0x0049E506, TEST AH, 5 / JNP: a NaN in either is not larger - the change taken off)
    if (maths::x87fn::fabs(velocity.z) < maths::x87fn::fabs(change.z) ||
        maths::x87fn::fabs(velocity.x) < maths::x87fn::fabs(change.x) ||
        maths::x87fn::fabs(velocity.y) < maths::x87fn::fabs(change.y)) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    velocity.x = static_cast<float>(maths::X87(velocity.x) - change.x);
    velocity.y = static_cast<float>(maths::X87(velocity.y) - change.y);
    velocity.z = static_cast<float>(maths::X87(velocity.z) - change.z);
    velocity.w = static_cast<float>(maths::X87(velocity.w) - change.w);
}

} // namespace

// 0x004FE1F0
void SkaterPhysicsModule::apply_friction(float friction)
{
    // (NOT ORIGINAL, round PHYS27: a career whose game worked it in doubles - career_physics.h kFrictionInDoubles)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kFrictionInDoubles)) {
        apply_friction_in_doubles(friction);
        return;
    }
    // (NOT ORIGINAL, round TWIN15: a career whose game multiplied the friction's rate first - kFrictionRateFirst)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kFrictionRateFirst)) {
        apply_friction_rate_first(entity()->vel(), frame_.length, friction);
        return;
    }
    // (NOT ORIGINAL, round TWINTH13: a career whose game slowed the velocity along its direction - kFrictionAlongDirection)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kFrictionAlongDirection)) {
        apply_friction_along_direction(entity()->vel(), frame_.length, friction);
        return;
    }
    maths::Vec4& velocity = entity()->vel();
    auto length_squared = static_cast<float>(length_sqr_unrounded(velocity));
    if (length_squared < kBarelyMovingSquared) {
        return;
    }
    auto slowing =
        static_cast<float>(maths::X87(length_squared) * frame_.length * friction * kFramesPerSecond);
    maths::Vec4 change = velocity;
    change.set_length(slowing);
    const maths::X87 change_squared =
        ((maths::X87(change.z) * change.z) + (maths::X87(change.x) * change.x)) +
        (maths::X87(change.y) * change.y);
    if (change_squared > length_squared) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    velocity.x -= change.x;
    velocity.y -= change.y;
    velocity.z -= change.z;
    velocity.w -= change.w;
}

// NOT ORIGINAL (round PHYS27) - apply_friction as THPS4's PartyMod works it (its replacement for THPS4.exe 0x004BB200,
// called at 0x004C0131; career_physics.h kFrictionInDoubles): the squared length summed x, y, z as floats; nothing below
// 0.00001; the slowing (friction x frame x 60 x squared length) over the length - its square root as floats - times the
// velocity, all in doubles; to rest when the change is longer than the squared length; else the velocity less the
// change, each component rounded once. Its w goes to 0 either way (the change's w is the velocity's own).
void SkaterPhysicsModule::apply_friction_in_doubles(float friction)
{
    maths::Vec4& velocity = entity()->vel();
    const float speed_squared = (velocity.x * velocity.x + velocity.y * velocity.y) + velocity.z * velocity.z;
    if (static_cast<double>(speed_squared) < static_cast<double>(kBarelyMovingSquared)) {
        return;
    }
    const double x = velocity.x;
    const double y = velocity.y;
    const double z = velocity.z;
    const double slowing =
        static_cast<double>(friction) * static_cast<double>(frame_.length) * kFramesPerSecond * speed_squared;
    const auto length =
        static_cast<float>(std::sqrt(static_cast<double>(static_cast<float>((x * x) + (y * y) + (z * z)))));
    const double scale = slowing / length;
    const double change_x = x * scale;
    const double change_y = y * scale;
    const double change_z = z * scale;
    if ((change_x * change_x) + (change_y * change_y) + (change_z * change_z) > speed_squared) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 0.0F);
        return;
    }
    velocity = maths::Vec4(static_cast<float>(x - change_x), static_cast<float>(y - change_y),
                           static_cast<float>(z - change_z), 0.0F);
}

// NOT ORIGINAL (round PHYS27) - apply_wheel_drag as THPS4's PartyMod works it (its replacement for THPS4.exe 0x004BB730's
// rolling friction 0x004BB5F0, called at 0x004C0138; kFrictionInDoubles): the length's square root as floats; slower
// than 0.0001 to rest; the change, the velocity (w too) x rolling friction x frame x 60 over the length, in doubles; to
// rest when the change is longer than the length; else the velocity less the change, each component rounded once. To
// rest is all four components 0.
void SkaterPhysicsModule::apply_wheel_drag_in_doubles()
{
    maths::Vec4& velocity = entity()->vel();
    const double x = velocity.x;
    const double y = velocity.y;
    const double z = velocity.z;
    const double w = velocity.w;
    const auto speed =
        static_cast<float>(std::sqrt(static_cast<double>(static_cast<float>((x * x) + (y * y) + (z * z)))));
    if (static_cast<double>(speed) < 0.0001) { // (a double constant, PartyMod's)
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 0.0F);
        return;
    }
    const double scale =
        static_cast<double>(friction_.rolling) * static_cast<double>(frame_.length) * kFramesPerSecond / speed;
    const double change_x = x * scale;
    const double change_y = y * scale;
    const double change_z = z * scale;
    const double change_w = w * scale;
    if ((change_x * change_x) + (change_y * change_y) + (change_z * change_z) >
        static_cast<double>(speed) * static_cast<double>(speed)) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 0.0F);
        return;
    }
    velocity = maths::Vec4(static_cast<float>(x - change_x), static_cast<float>(y - change_y),
                           static_cast<float>(z - change_z), static_cast<float>(w - change_w));
}

// 0x004FE320
bool SkaterPhysicsModule::should_brake()
{
    const objects::PadInputModule* input = input_;
    if ((auto_kick_ == 0U) && (input->pad_primary().button_box().held_down() == 0U) &&
        speed_of(entity()->vel()) < kSlow) {
        return true;
    }
    if ((input->pad_primary().btn_down().held_down() == 0U) || (can_brake_ == 0U)) {
        return false;
    }
    if (speed_of(entity()->vel()) < kSlow) {
        return true;
    }
    if ((input->pad_primary().right_side().held_down() == 0U) && (input->pad_primary().left_side().held_down() == 0U)) {
        return true;
    }
    // NOT ORIGINAL (round PHYSDIFF): turning never brakes in a career whose game had no backwards test
    // (career_physics.h kNoBrakeWhileTurning).
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kNoBrakeWhileTurning)) {
        return false;
    }
    const objects::GameEntity* object = object_of(this);
    const maths::Vec4& v = object->vel();
    const maths::Vec4& facing = core::at(object->basis_frame().row, 2);
    const maths::X87 along = ((maths::X87(v.z) * facing.z) + (maths::X87(v.y) * facing.y)) +
                         (maths::X87(facing.x) * v.x);
    return along < 0.0;
}

// 0x004FE420
bool SkaterPhysicsModule::may_turn_on_slope()
{
    auto speed = static_cast<float>(speed_of(entity()->vel()));
    if (!(skater::career_physics::fetch_float(kSlopeTurnSpeed) > speed)) {
        return false;
    }
    return skater::career_physics::fetch_float(kSlopeTurnNormal) > ground_.floor_normal.y;
}

// 0x004FE490
bool SkaterPhysicsModule::can_push_off()
{
    const objects::PadInputModule* input = input_;
    if (no_kick_ != 0U) {
        return false;
    }
    if ((auto_kick_ == 0U) && (input->pad_primary().button_box().held_down() == 0U)) {
        return false;
    }
    if (input->pad_primary().btn_down().held_down() != 0U) {
        return false;
    }
    auto speed = static_cast<float>(speed_of(entity()->vel()));
    const bool crouched = state_->flag(PoseFlag::kCrouched).on != 0 || (crouch_stats_ != 0U);
    auto limit = static_cast<float>(stat_value(object_of(this), crouched ? kPushSpeedCrouched : kKickoffSpeed));
    return !(limit < speed);
}

// 0x004FE530
void SkaterPhysicsModule::push_off()
{
    objects::GameEntity* object = object_of(this);
    maths::Vec4 direction;
    if (lock_velocity_ != 0U) {
        direction = object->vel();
        const maths::Vec4& v = direction;
        const maths::X87 speed = maths::x87fn::sqrt(((maths::X87(v.z) * v.z) + (maths::X87(v.y) * v.y)) +
                                       (maths::X87(v.x) * v.x));
        if (speed < kLockedSlow) {
            direction = core::at(object->basis_frame().row, 2);
        } else {
            direction.make_unit();
        }
    } else {
        direction = core::at(object->basis_frame().row, 2);
    }
    const bool crouched = state_->flag(PoseFlag::kCrouched).on != 0 || (crouch_stats_ != 0U);
    auto push = static_cast<float>(stat_value(object, crouched ? kPushCrouched : kPush));
    const maths::X87 frame = frame_.length;
    auto x = static_cast<float>(maths::X87(direction.x) * push * frame);
    const maths::X87 y = maths::X87(direction.y) * push * frame;
    const maths::X87 z = maths::X87(static_cast<float>(maths::X87(direction.z) * push)) * frame;
    auto w =
        static_cast<float>(maths::X87(static_cast<float>(maths::X87(direction.w) * push)) * frame);
    maths::Vec4& velocity = entity()->vel();
    velocity.x += x;
    velocity.y = static_cast<float>(velocity.y + y);
    velocity.z = static_cast<float>(velocity.z + z);
    velocity.w += w;
}

// 0x004FE6A0
void SkaterPhysicsModule::apply_stance_friction()
{
    objects::GameEntity* object = object_of(this);
    float crouched = tuning_float_lookup(kFrictionCrouched, object);
    float standing = tuning_float_lookup(kFriction, object);
    if (limits_.time != 0.0F) {
        crouched = limits_.friction;
        standing = crouched;
    }
    apply_friction(state_->flag(PoseFlag::kCrouched).on != 0 ? crouched : standing);
}

// 0x004FE730
void SkaterPhysicsModule::apply_wheel_drag()
{
    // (NOT ORIGINAL, round PHYS27: kFrictionInDoubles)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kFrictionInDoubles)) {
        apply_wheel_drag_in_doubles();
        return;
    }
    // (NOT ORIGINAL, round TWIN15: kFrictionRateFirst)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kFrictionRateFirst)) {
        apply_wheel_drag_rate_first(entity()->vel(), frame_.length, friction_.rolling);
        return;
    }
    // (NOT ORIGINAL, round TWINTH13: kFrictionAlongDirection)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kFrictionAlongDirection)) {
        apply_wheel_drag_along_direction(entity()->vel(), frame_.length, friction_.rolling);
        return;
    }
    maths::Vec4& velocity = entity()->vel();
    const maths::X87 x = velocity.x;
    const maths::X87 w = velocity.w;
    const float vy = velocity.y;
    const float vz = velocity.z;
    const maths::X87 speed = maths::x87fn::sqrt(((maths::X87(vz) * vz) + (maths::X87(vy) * vy)) + (x * x));
    auto speed_rounded = static_cast<float>(speed);
    if (speed < kStill) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    const maths::X87 friction_scale =
        maths::X87(frame_.length) / speed_rounded * friction_.rolling * kFramesPerSecond;
    auto dx = static_cast<float>(friction_scale * x);
    auto dy = static_cast<float>(vy * friction_scale);
    auto dz = static_cast<float>(vz * friction_scale);
    const maths::X87 dw = w * friction_scale;
    const maths::X87 change_squared =
        ((maths::X87(dz) * dz) + (maths::X87(dy) * dy)) + (maths::X87(dx) * dx);
    if (maths::X87(speed_rounded) * speed_rounded < change_squared) {
        velocity = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    velocity.x -= dx;
    velocity.y -= dy;
    velocity.z -= dz;
    velocity.w = static_cast<float>(velocity.w - dw);
}

// 0x004FE860
void SkaterPhysicsModule::turn_to_normal(maths::Vec4 normal)
{
    if (park_editing::ParkBuilderMode::sole()->editor_state() != kOff && normal.y > 0.0F) {
        const maths::Vec4& position = entity()->at_point();
        maths::Vec4 end;
        end.x = static_cast<float>(static_cast<float>(normal.x * maths::X87(kNormalFeeler)) + position.x);
        end.y = static_cast<float>(static_cast<float>(normal.y * maths::X87(kNormalFeeler)) + position.y);
        end.z = static_cast<float>(static_cast<float>(normal.z * maths::X87(kNormalFeeler)) + position.z);
        end.w = static_cast<float>((normal.w * maths::X87(kNormalFeeler)) + position.w);
        render::ProbeRay feeler(&position, &end);
        if (feeler.get_hit_shape(true, false) != 0) {
            normal = maths::Vec4(0.0F, 1.0F, 0.0F, 1.0F);
        }
    }
    if (ground_.floor_normal != normal) {
        ground_.floor_normal = normal;
        ground_.old_normal = ground_.drawn_normal;
        ground_.normal_blend = 1.0F;
        core::at(entity()->basis_frame().row, 1) = normal;
        entity()->basis_frame().square_up_axes(1);
    }
}

// 0x004FEA50
void SkaterPhysicsModule::update_ground_normal()
{
    float& blend = ground_.normal_blend;
    if (blend != 0.0F) {
        if (ground_.old_normal == ground_.floor_normal) {
            blend = 0.0F;
        } else {
            const maths::X87 rate = skater::career_physics::fetch_float(kNormalBlendRate);
            // (NOT ORIGINAL, round TWINTH13: the frame length times 60 first in a career whose game did so -
            // career_physics.h kNormalBlendFramesFirst)
            const maths::X87 step =
                skater::career_physics::differs(skater::career_physics::EngineDifference::kNormalBlendFramesFirst)
                    ? rate * (maths::X87(frame_.length) * kFramesPerSecond)
                    : rate * frame_.length * kFramesPerSecond;
            const maths::X87 left = blend - step;
            auto remaining_blend = static_cast<float>(left);
            blend = remaining_blend;
            if (left > 0.0 || left != left) {
                maths::Vec4 blended;
                walk::get_lerp(&blended, &ground_.floor_normal, &ground_.old_normal, remaining_blend);
                ground_.drawn_normal = blended;
                ground_.drawn_normal.make_unit();
            } else {
                blend = 0.0F;
                ground_.drawn_normal = ground_.floor_normal;
            }
        }
    }
    if (core::at(ground_.display_matrix.row, 1) != ground_.drawn_normal) {
        core::at(ground_.display_matrix.row, 1) = ground_.drawn_normal;
        maths::Mat4& display = ground_.display_matrix;
        display.square_up_axes(1);
        core::at(display.row, 0) = core::at(entity()->basis_frame().row, 0);
        core::at(ground_.display_matrix.row, 2) = core::at(entity()->basis_frame().row, 2);
    }
}

// 0x004FEBA0
void SkaterPhysicsModule::start_vert_air()
{
    const collision_events::RowsNoteAtExit note(this, "vert"); // (not original: round TWINTH13, the twin's mx= note)
    if (state_->flag(PoseFlag::kOnVert).on == 0U) {
        set_timed_flag(this, PoseFlag::kVertAir, 0);
        return;
    }
    const objects::GameEntity* object = object_of(this);
    tracking_print(3, &object->old_pos(), &object->at_point());
    maths::Vec4 across = ground_.floor_normal;
    vert_.wall_normal = ground_.floor_normal;
    vert_.takeoff = entity()->old_pos();
    vert_.takeoff.y = static_cast<float>(vert_.takeoff.y - 1.0);
    across.y = 0.0F;
    if (!(maths::x87fn::sqrt((maths::X87(across.z) * across.z) + (maths::X87(across.x) * across.x)) > kFlat)) {
        set_timed_flag(this, PoseFlag::kVertAir, 0);
        return;
    }
    across.make_unit();
    entity()->vel().align_to_plane(across);
    turn_to_normal(across);
    vert_.facing = core::at(entity()->basis_frame().row, 2);
    vert_.facing.y = -vert_.facing.y;
    const maths::X87 out = skater::career_physics::fetch_float(kVertPushOut);
    maths::Vec4& position = entity()->at_point();
    auto y = static_cast<float>(across.y * out);
    auto z = static_cast<float>(across.z * out);
    auto w = static_cast<float>(across.w * out);
    position.x = static_cast<float>((across.x * out) + position.x);
    position.y += y;
    position.z += z;
    position.w += w;
    set_timed_flag(this, PoseFlag::kVertAir, 1);
    set_timed_flag(this, PoseFlag::kVertWall, 1);
    set_timed_flag(this, PoseFlag::kSpin, 1);
    vert_.step = kVertStep;
}

} // namespace skater

