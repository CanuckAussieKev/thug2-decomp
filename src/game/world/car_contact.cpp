// NOT ORIGINAL (round T3CARS) - a THPS3 vehicle meeting the skater: see car_contact.h. From THPS3.exe's 0x00484C00,
// 0x0048AB90 and 0x004AA4E0.

#include "base/maths/x87.h"
#include "game/world/car_contact.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <utility>

#include <gsl/pointers>

#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/objects/entity.h"
#include "engine/objects/game_hooks.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "game/rider/career_physics.h"
#include "game/rider/core_physics.h"
#include "game/rider/physics_control.h"
#include "game/rider/skater_state.h"
#include "platform/run_log.h"

namespace objects {

namespace {

constexpr uint32_t kSkaterPhysicsControl = 0xD9151D4D; // SkaterPhysicsControl
constexpr uint32_t kSkaterCorePhysics = 0x5BD63B29;    // SkaterCorePhysics
constexpr uint32_t kCarBail = 0xB0767AAB;              // CarBail (an exception)
constexpr uint32_t kCarplant = 0xC2B3963A;             // Carplant (an exception)
constexpr uint32_t kFlailLeft = 0xB4101D70;            // FlailLeft (an exception)
constexpr uint32_t kMinCarHeightDiff = 0xC5960A73;      // min_car_height_diff
constexpr uint32_t kMinCarHeightDownwards = 0x22C91F00; // min_car_height_downwards

// THPS3's skater's box (THPS3.exe 0x004B5070: +0x6C / +0x5C, its radius +0x8C) - the up axis's ends and the radius.
constexpr float kSkaterBoxBottom = -40.6938F;
constexpr float kSkaterBoxTop = 34.1031F;
constexpr float kSkaterRadius = 39.155F;
// 0x0048AB90's point: 6 units towards the vehicle (0x0058E0FC), 36 up (0x0058E10C).
constexpr float kTowards = 6.0F;
constexpr float kRaise = 36.0F;
// 0x004AA4E0: 5 up (0x0058DF7C), the speed that knocks down (0x0058D858), the push's extra speed (0x0058E348), the
// scale (0x0058E9B8), the knock-down's upward speed (200.0).
constexpr float kLift = 5.0F;
constexpr float kKnockSpeed = 100.0F;
constexpr float kPushExtra = 50.0F;
constexpr float kScale = 1.5F;
constexpr float kKnockUp = 200.0F;
constexpr int kGroundState = 0;
constexpr int kAirState = 1;

// THPS3's skater's car-hit gate (his +0x8390, a flag with its time): set in his every frame (0x004A8620, at 0x004A8B49)
// while he is on the ground or not rising (his velocity's y <= 0), cleared by a hit (0x004AA4E0's first test - no
// flag, no hit). Once a vehicle has met him he can't be met again until he is down or falling: knocked into the air he
// isn't hit again on the way up. One per skater (by his id), shared by every vehicle; the skater's own gate is read
// where the hit is tested (each vehicle's frame), from the state THPS3 set it by.
std::unordered_map<uint32_t, bool>& hit_spent()
{
    static core::NoDestroy<std::unordered_map<uint32_t, bool>> spent;
    return spent.get();
}

// (0x004A8B2C, in THPS3's skater's frame) the gate armed again while he is on the ground or not rising - here each
// vehicle's frame, before its test: the same frame's state the hit reads.
void rearm_hit(GameEntity* skater)
{
    auto found = hit_spent().find(skater->ident());
    if (found == hit_spent().end() || !found->second) {
        return;
    }
    auto* core = core::down_cast<skater::SkaterPhysicsModule>(skater->fetch_module(kSkaterCorePhysics));
    if (core->state()->cur_phase() == kGroundState || skater->vel().y <= 0.0F) {
        found->second = false;
    }
}

float dot3(const maths::Vec4& a, const maths::Vec4& b) { return (a.x * b.x) + (a.y * b.y) + (a.z * b.z); }

// The segment from `a` to `b` meets the box (both ends and the box in the same space; the box's faces included).
bool segment_meets_box(const maths::Vec4& a, const maths::Vec4& b, const maths::Vec4& low, const maths::Vec4& high)
{
    float enter = 0.0F;
    float leave = 1.0F;
    for (int axis = 0; axis < 3; ++axis) {
        const float from = a[axis];
        const float step = b[axis] - from;
        if (step == 0.0F) {
            if (from < low[axis] || from > high[axis]) {
                return false;
            }
            continue;
        }
        float t0 = (low[axis] - from) / step;
        float t1 = (high[axis] - from) / step;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        enter = std::max(enter, t0);
        leave = std::min(leave, t1);
        if (enter > leave) {
            return false;
        }
    }
    return true;
}

} // namespace

gsl::owner<ObjectModule*> CarContactModule::fabricate() { return new CarContactModule; }

CarContactModule::CarContactModule() { set_kind_tag(kType); }

CarContactModule::~CarContactModule() = default;

void CarContactModule::configure_from_data(script::Struct* params)
{
    params->fetch_vec(kBoxMinParam, &box_min_, 0);
    params->fetch_vec(kBoxMaxParam, &box_max_, 0);
    const float dx = box_max_.x - box_min_.x;
    const float dy = box_max_.y - box_min_.y;
    const float dz = box_max_.z - box_min_.z;
    radius_ = 0.5F * maths::x87fn::sqrt((dx * dx) + (dy * dy) + (dz * dz));
}

void CarContactModule::tick_frame()
{
    GameEntity* car = entity();
    const maths::Vec4& pos = car->at_point();
    // (0x00484C00: the move since the last frame over the frame's length)
    maths::Vec4 velocity{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    const maths::X87 frame = frame_clock::get_slomo_frame_seconds();
    if (moved_ && frame > 0.0) {
        const auto inverse = static_cast<float>(1.0 / frame);
        velocity = {.x = (pos.x - last_pos_.x) * inverse,
                    .y = (pos.y - last_pos_.y) * inverse,
                    .z = (pos.z - last_pos_.z) * inverse,
                    .w = 0.0F};
    }
    if (!moved_) {
        get_log("car-contact: vehicle %08x at (%.0f, %.0f, %.0f)", car->ident(), pos.x, pos.y, pos.z);
    }
    last_pos_ = pos;
    moved_ = true;

    const GameHooks& hooks = game_hooks();
    if (hooks.rider_count == nullptr || hooks.rider_at == nullptr) {
        return;
    }
    const maths::Mat4& frame_of_car = car->basis_frame();
    for (int i = 0; i < hooks.rider_count(); ++i) {
        GameEntity* skater = hooks.rider_at(i);
        if (skater == nullptr || skater->is_local_skater() == 0U) {
            continue;
        }
        rearm_hit(skater);
        // (0x0048AB90) far apart: no test
        maths::Vec4 offset = skater->at_point();
        offset -= pos;
        if (maths::x87fn::sqrt(dot3(offset, offset)) > 2.0F * (radius_ + kSkaterRadius)) {
            continue;
        }
        // The point: 6 towards the vehicle (horizontally), 36 up; the segment along the skater's up axis.
        maths::Vec4 towards{.x = -offset.x, .y = 0.0F, .z = -offset.z, .w = 0.0F};
        const float across = maths::x87fn::sqrt(dot3(towards, towards));
        if (across > 0.0F) {
            towards *= kTowards / across;
        }
        maths::Vec4 centre = offset;
        centre += towards;
        centre.y += kRaise;
        const maths::Vec4& up = skater->basis_frame().row[1];
        maths::Vec4 bottom = up;
        bottom *= kSkaterBoxBottom;
        bottom += centre;
        maths::Vec4 top = up;
        top *= kSkaterBoxTop;
        top += centre;
        // In the vehicle's own space (its rotation rows: right, up, at).
        const auto local = [&frame_of_car](const maths::Vec4& v) {
            return maths::Vec4{.x = dot3(v, frame_of_car.row[0]),
                               .y = dot3(v, frame_of_car.row[1]),
                               .z = dot3(v, frame_of_car.row[2]),
                               .w = 1.0F};
        };
        if (segment_meets_box(local(bottom), local(top), box_min_, box_max_)) {
            hit(skater, velocity);
        }
    }
}

// (0x004AA4E0)
void CarContactModule::hit(GameEntity* skater, const maths::Vec4& velocity) const
{
    const RiderPoseState* pose = core::down_cast<RiderBoardPhysics>(skater->fetch_module(kSkaterPhysicsControl))->pose();
    if (pose->in_vehicle() != 0U || pose->physics_mode() != RiderPoseState::PhysicsMode::kSkating) {
        return;
    }
    auto* core = core::down_cast<skater::SkaterPhysicsModule>(skater->fetch_module(kSkaterCorePhysics));
    const int state = core->state()->cur_phase();
    // (the gate, 0x004AA4F4: no hit until it is armed again - rearm_hit -, then spent by this one)
    bool& spent = hit_spent()[skater->ident()];
    if (spent) {
        return;
    }
    spent = true;
    const GameEntity* car = entity();
    const float height = box_max_.y - box_min_.y;
    const float above = std::max(0.0F, skater->at_point().y - (car->at_point().y + box_min_.y));
    const float limit = skater->vel().y < 0.0F ? skater::career_physics::fetch_float(kMinCarHeightDownwards)
                                                : skater::career_physics::fetch_float(kMinCarHeightDiff);
    if (state != kGroundState && height - above <= limit) {
        get_log("car-contact: Carplant vehicle=%08x above=%.1f height=%.1f", car->ident(), above, height);
        skater->post_own_event(kCarplant, nullptr);
        return;
    }
    // Away from the vehicle, horizontally.
    maths::Vec4 away{.x = skater->at_point().x - car->at_point().x,
                     .y = 0.0F,
                     .z = skater->at_point().z - car->at_point().z,
                     .w = 0.0F};
    const float across = maths::x87fn::sqrt(dot3(away, away));
    if (across > 0.0F) {
        away *= 1.0F / across;
    }
    float speed = maths::x87fn::sqrt(dot3(velocity, velocity));
    skater->at_point().y += kLift;
    maths::Vec4& vel = skater->vel();
    uint32_t event = kFlailLeft;
    if (speed > kKnockSpeed || state == kAirState) {
        core->reset_to_air(nullptr);
        speed = std::max(speed, kKnockSpeed);
        vel = away;
        vel *= speed * kScale;
        vel.y = kKnockUp;
        event = kCarBail;
    } else {
        vel = away;
        vel *= (speed + kPushExtra) * kScale;
    }
    get_log("car-contact: %s vehicle=%08x speed=%.1f state=%d", event == kCarBail ? "CarBail" : "FlailLeft",
            car->ident(), speed, state);
    skater->post_own_event(event, nullptr);
    // Facing where he is sent: the at row the velocity, the right row up x at (THPS3's), made square again.
    maths::Mat4& facing = skater->basis_frame();
    maths::Vec4 at = vel;
    at.w = 0.0F;
    const float length = maths::x87fn::sqrt(dot3(at, at));
    if (length > 0.0F) {
        at *= 1.0F / length;
        const maths::Vec4& up = facing.row[1];
        facing.row[2] = at;
        facing.row[0] = {.x = (up.y * at.z) - (up.z * at.y),
                         .y = (up.z * at.x) - (up.x * at.z),
                         .z = (up.x * at.y) - (up.y * at.x),
                         .w = 0.0F};
        facing.square_up_axes(2);
        maths::Mat4& shown = core->display_matrix();
        for (int axis = 0; axis < 3; ++axis) {
            shown[axis] = facing[axis];
        }
    }
}

} // namespace objects
