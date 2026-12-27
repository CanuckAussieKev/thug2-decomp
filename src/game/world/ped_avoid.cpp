// NOT ORIGINAL (round TWINTH26) - a THPS3 pedestrian's dodge: see ped_avoid.h. From THPS3.exe's 0x00494710 (Ped_AvoidSkater),
// 0x004948D0 (its motion), 0x00494840 (its animations) and 0x0040FD50 (the heading's angle).
//
// The maths is THPS3's at its x87's 24 bits (each operation rounded to a float, base/maths/x87.h): plain float
// arithmetic in its order of operations.

#include "game/world/ped_avoid.h"

#include <array>
#include <cmath>
#include <cstdint>

#include <gsl/pointers>

#include "base/core/checked_index.h"
#include "base/core/down_cast.h"
#include "base/maths/mat4.h"
#include "base/maths/trig.h"
#include "base/maths/vec4.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/entity.h"
#include "engine/objects/game_hooks.h"
#include "engine/objects/motion.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "platform/run_log.h"

namespace objects {

namespace {

constexpr uint32_t kPedAvoidSkater = 0xEA96755A;   // Ped_AvoidSkater
constexpr uint32_t kJumpLeft = 0x733DA756;         // JumpLeft
constexpr uint32_t kIdle = 0x23DB4AEA;             // Idle
constexpr uint32_t kJumpForward = 0x4DE2C9E8;      // JumpForward
constexpr uint32_t kJumpBack = 0x64948109;         // JumpBack
constexpr uint32_t kSpeed = 0x882690C9;            // (the jump's speed - its name isn't in THPS3's scripts)
constexpr uint32_t kJumpTime = 0x66CED87B;         // jumpTime
constexpr uint32_t kLandedEscapeJump = 0xFE501CF6; // LandedEscapeJump (an exception)
constexpr uint32_t kMotion = 0x0A015E17;           // motion (a component)
constexpr uint32_t kAnim = 0x98549BA4;             // Anim
constexpr uint32_t kObjPlayAnim = 0x2CB9AD09;      // Obj_PlayAnim
constexpr uint32_t kObjSetAnimCycleMode = 0x58C52F64; // Obj_SetAnimCycleMode
constexpr uint32_t kObjFlip = 0x27A98022;          // Obj_Flip
constexpr uint32_t kObjAnimationFlipped = 0x6ECEB234; // Obj_AnimationFlipped

constexpr float kDefaultSpeed = 72.0F;    // 0x42900000 (inches a second)
constexpr float kFeet = 12.0F;            // 0x0058D780
constexpr float kDefaultJumpTime = 0.666F; // 0x3F2A7EFA
constexpr float kPi = 3.14159274F;        // 0x0058E920
constexpr float kQuarter = 0.25F;         // 0x0058D650
constexpr float kHalf = 0.5F;             // 0x0058D788

constexpr int kUp = 1; // the matrix's rows
constexpr int kAt = 2;

// 0x0040EFC0: x x + y y + z z.
float length_squared(const maths::Vec4& v) { return ((v.x * v.x) + (v.y * v.y)) + (v.z * v.z); }
// 0x0040E410: z z' + y y' + x x'.
float dot(const maths::Vec4& a, const maths::Vec4& b) { return ((a.z * b.z) + (a.y * b.y)) + (a.x * b.x); }
// 0x00484760: a - b.
maths::Vec4 minus(const maths::Vec4& a, const maths::Vec4& b)
{
    return {.x = a.x - b.x, .y = a.y - b.y, .z = a.z - b.z, .w = a.w - b.w};
}

// 0x0040FD50 (row `ref` = 2, `normal` = 1 here): the signed angle from the matrix's row `ref` to `v` about row `normal` -
// `v` flattened onto the normal's plane (0x0040FA20), its length (y y + z z) + x x; 0 for none; made unit; acos of
// its dot with the row (no clamp), negated; positive when the cross product's largest component (0x0040FC50) and the
// normal's same component have the same sign.
float angle_about(const maths::Mat4& matrix, const maths::Vec4& v, int ref, int normal)
{
    maths::Vec4 flat = v;
    flat.flatten_onto_plane(core::at(matrix.row, normal));
    const float length = std::sqrt(((flat.y * flat.y) + (flat.z * flat.z)) + (flat.x * flat.x));
    if (length == 0.0F) {
        return 0.0F;
    }
    if (length > 0.0F) {
        const float inverse = 1.0F / length;
        flat.x = inverse * flat.x;
        flat.y = flat.y * inverse;
        flat.z = flat.z * inverse;
    }
    const maths::Vec4& row = core::at(matrix.row, ref);
    const float negated = -maths::runtime32::acos(((flat.z * row.z) + (flat.y * row.y)) + (flat.x * row.x));
    // (0x0040FE1C-0x0040FE63: the row x `v`)
    const maths::Vec4 cross{.x = (flat.z * row.y) - (flat.y * row.z),
                            .y = (flat.x * row.z) - (flat.z * row.x),
                            .z = (flat.y * row.x) - (flat.x * row.y),
                            .w = 1.0F};
    int axis = 0;
    const bool cross_positive = cross.dominant_axis_index(&axis) > 0.0F;
    const bool normal_positive = core::at(matrix.row, normal)[axis] > 0.0F;
    return cross_positive == normal_positive ? -negated : negated;
}

AnimBlenderComponent* blender_of(GameEntity* ped)
{
    ObjectModule* found = ped->fetch_module(AnimBlenderComponent::kType);
    return found != nullptr ? core::down_cast<AnimBlenderComponent>(found) : nullptr;
}

// 0x00481F80(anim, 0, 0): played once - the ped's Obj_PlayAnim Anim=<anim>.
void play_once(AnimBlenderComponent* blender, uint32_t anim)
{
    script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kAnim}, anim);
    blender->pass_to_channel(kObjPlayAnim, params.get(), nullptr);
}

} // namespace

gsl::owner<ObjectModule*> PedAvoidModule::fabricate() { return new PedAvoidModule; }

PedAvoidModule::PedAvoidModule() { set_kind_tag(kType); }

PedAvoidModule::~PedAvoidModule() = default;

void PedAvoidModule::register_script_functions()
{
    static constexpr std::array<const char*, 1> kNames = {"Ped_AvoidSkater"};
    script::publish_method_table(kNames);
}

int PedAvoidModule::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* /*script*/)
{
    if (name != kPedAvoidSkater) {
        return 2;
    }
    // (0x00494734-0x0049483B) the animations' names, the speed (feet a second, in inches) and the jump's time
    if (!params->read_hash_value(kJumpLeft, &jump_left_, 0)) {
        jump_left_ = kJumpLeft;
    }
    if (!params->read_hash_value(kIdle, &idle_, 0)) {
        idle_ = kIdle;
    }
    if (!params->read_hash_value(kJumpForward, &jump_forward_, 0)) {
        jump_forward_ = kJumpForward;
    }
    if (!params->read_hash_value(kJumpBack, &jump_back_, 0)) {
        jump_back_ = kJumpBack;
    }
    if (params->fetch_float(kSpeed, &speed_, 0)) {
        speed_ = speed_ * kFeet;
    } else {
        speed_ = kDefaultSpeed;
    }
    if (!params->fetch_float(kJumpTime, &jump_time_, 0)) {
        jump_time_ = kDefaultJumpTime;
    }
    step_ = 0;
    dodging_ = true;
    get_log("ped-avoid: %08x dodges the skater", entity()->ident());
    return 1;
}

void PedAvoidModule::tick_frame()
{
    if (!dodging_) {
        return;
    }
    switch (step_) {
    case 0:
        start_jump();
        break;
    case 1:
        choose_target();
        break;
    case 2:
        move_towards_target();
        break;
    case 3:
        land();
        break;
    default:
        break;
    }
}

// 0x00494907
void PedAvoidModule::start_jump()
{
    GameEntity* ped = entity();
    if (ObjectModule* motion = ped->fetch_module(kMotion)) {
        core::down_cast<KinematicsModule>(motion)->motion_flags() = 0U; // (+0x160 = 0)
    }
    const GameHooks& hooks = game_hooks();
    GameEntity* skater = hooks.rider_at != nullptr ? hooks.rider_at(0) : nullptr; // (0x004367E0(0) -> 0x004384D0)
    if (skater == nullptr) {
        return;
    }
    const maths::Vec4& to = skater->at_point();
    const maths::Vec4& at = ped->at_point();
    maths::Vec4& way = sides_.front();
    way = {.x = to.x - at.x, .y = 0.0F, .z = to.z - at.z, .w = to.w - at.w};
    const float length = std::sqrt(length_squared(way));
    if (length > 0.0F) {
        const float inverse = 1.0F / length;
        way.x = inverse * way.x;
        way.y = inverse * way.y;
        way.z = inverse * way.z;
    }
    sides_.back() = {.x = way.z, .y = 0.0F, .z = 0.0F - way.x, .w = 1.0F};
    for (maths::Vec4& side : sides_) {
        side.x = speed_ * side.x;
        side.y = speed_ * side.y;
        side.z = speed_ * side.z;
        side.w = speed_ * side.w;
    }
    side_ = 1;
    ++step_;
}

// 0x00494AB4
void PedAvoidModule::choose_target()
{
    GameEntity* ped = entity();
    const GameHooks& hooks = game_hooks();
    GameEntity* skater = hooks.rider_at != nullptr ? hooks.rider_at(0) : nullptr;
    auto* motion = core::down_cast<KinematicsModule>(ped->fetch_module(kMotion));
    if (skater == nullptr || motion == nullptr) {
        return;
    }
    const maths::Vec4& stored = motion->stored_pos();
    const maths::Vec4& side = core::at(sides_, side_);
    const maths::Vec4 plus{.x = stored.x + side.x, .y = stored.y + side.y, .z = stored.z + side.z, .w = stored.w + side.w};
    const maths::Vec4 less{.x = stored.x - side.x, .y = stored.y - side.y, .z = stored.z - side.z, .w = stored.w - side.w};
    const maths::Vec4 from_plus = minus(skater->at_point(), plus);
    const maths::Vec4 from_less = minus(skater->at_point(), less);
    // (0x00494C48: the one farther from the skater; the other on a tie)
    target_ = dot(from_plus, from_plus) > dot(from_less, from_less) ? plus : less;
    start_ = ped->at_point();
    side_ = side_ == 0 ? 1 : 0;
    time_ = 0.0F;
    // (0x00494CF8-0x00494D46) which way the target lies: the angle from the heading about the up axis, THPS3's sign
    // (the world mirrored in z turns it round), + pi/4 (into 0 - 2 pi), in quarter turns, truncated
    const maths::Vec4 delta = minus(target_, start_);
    float angle = -angle_about(ped->basis_frame(), delta, kAt, kUp) + (kPi * kQuarter);
    if (angle < 0.0F) {
        angle = angle + (kPi + kPi);
    }
    const auto quarter = static_cast<int>(angle / (kPi * kHalf));
    play_jump(quarter);
    get_log("ped-avoid: %08x jumps (%d) towards (%.2f, %.2f, %.2f)", ped->ident(), quarter, target_.x, target_.y, target_.z);
    ++step_;
}

// 0x00494D75
void PedAvoidModule::move_towards_target()
{
    GameEntity* ped = entity();
    const maths::Vec4 delta = minus(target_, start_);
    time_ = static_cast<float>(frame_clock::get_slomo_frame_seconds()) + time_;
    maths::Vec4& pos = ped->at_point();
    if (!(time_ < jump_time_)) {
        pos = target_;
        ++step_;
        return;
    }
    // (0x0040E3E0, then 0x00494E90: the delta times the time, times 1 / jumpTime; 0x004856A0 added to the start)
    const float inverse = 1.0F / jump_time_;
    pos = start_;
    pos.x = (time_ * delta.x) * inverse + pos.x;
    pos.y = (time_ * delta.y) * inverse + pos.y;
    pos.z = (time_ * delta.z) * inverse + pos.z;
    pos.w = (time_ * delta.w) * inverse + pos.w;
}

// 0x00494E0D
void PedAvoidModule::land()
{
    GameEntity* ped = entity();
    AnimBlenderComponent* blender = blender_of(ped);
    if (blender == nullptr || !blender->is_clip_done()) {
        return;
    }
    play_once(blender, idle_);
    script::StructPtr none = script::make_struct();
    blender->pass_to_channel(kObjSetAnimCycleMode, none.get(), nullptr); // (0x004829B0(2, 1): cycling)
    step_ = 0;
    dodging_ = false;
    ped->post_own_event(kLandedEscapeJump, nullptr); // (0x0048F930)
}

// 0x00494840: 0 / 4 JumpForward; 1 JumpLeft unflipped; 2 JumpBack; 3 JumpLeft flipped (0x00482540: the flip set)
void PedAvoidModule::play_jump(int quarter)
{
    AnimBlenderComponent* blender = blender_of(entity());
    if (blender == nullptr) {
        return;
    }
    uint32_t anim = jump_forward_;
    if (quarter == 1 || quarter == 3) {
        script::StructPtr none = script::make_struct();
        const bool flipped = blender->pass_to_channel(kObjAnimationFlipped, none.get(), nullptr) == 1;
        if (flipped != (quarter == 3)) {
            blender->pass_to_channel(kObjFlip, none.get(), nullptr);
        }
        anim = jump_left_;
    } else if (quarter == 2) {
        anim = jump_back_;
    } else if (quarter != 0 && quarter != 4) {
        return; // (0x0049484A: past the table, nothing)
    }
    play_once(blender, anim);
}

} // namespace objects
