// The skater's rotate component (GameObjects::RiderTurning): see rotate_component.h.

#include "base/maths/x87.h"
#include "game/rider/rotate_component.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <gsl/pointers>

#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "engine/objects/entity.h"
#include "engine/objects/camera_lookaround.h"
#include "game/rider/career_physics.h"
#include "game/rider/collision_events.h"
#include "game/rider/core_physics.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"

namespace objects {

namespace {

constexpr uint32_t kSkaterRotate = 0x52D61A0D, kSkaterCorePhysics = 0x5BD63B29;
constexpr uint32_t kRotate = 0xC876ADF3;
constexpr uint32_t kDuration = 0x79A07F3F, kSeconds = 0xD029F619, kSecond = 0x49E0EE96, kFrames = 0x019176C5,
                   kFrame = 0x4A07C332, kX = 0x7323E97C, kY = 0x0424D9EA, kZ = 0x9D2D8850, kNode = 0x7A8017BA;

constexpr float kRadiansPerDegree = 0.01745329238474369F; // 0x00645464
constexpr float kDegreesPerRadian = 57.2957763671875F;    // 0x00645468
constexpr float kSecondsPerMs = 0.001F;                   // 0x006461D8
constexpr float kSecondsPerFrame = 0.0166666675F;         // 0x006463B8

maths::Mat4& core_matrix(skater::SkaterPhysicsModule* core_physics) { return core_physics->display_matrix(); }
// The core physics' matrix set from its object's.
void core_matrix_from_object(skater::SkaterPhysicsModule* core_physics)
{
    core_matrix(core_physics) = core_physics->entity()->basis_frame();
}
// m = rotation * m (D3DXMatrixMultiply, linked library code).
void turn_by(maths::Mat4& matrix, const maths::Mat4& rotation) { maths::matrix_multiply(&matrix, &rotation, &matrix); }

// NOT ORIGINAL (round PHYS4): a turn of a career whose game turned at a fixed rate (career_physics.h kTurnFixedRate)
// is marked in the turn's spare byte; it keeps the degrees and the duration as Rotate read them (`remaining` the signed
// degrees, `turned` the seconds so far) - the original's layout kept.
constexpr uint8_t kFixedRateTurn = 1;
bool fixed_rate(const RiderTurning::Turn& turn) { return core::at(turn.pad11, 0) == kFixedRateTurn; }
constexpr float kPi = 3.14159274F;           // (THPS3.exe 0x0058E9A8, THPS4.exe 0x0058AF60)
constexpr float kInverse180 = 0.00555555569F; // (THPS3.exe 0x0058E9CC, THPS4.exe 0x005892F8)
constexpr float kDegreesInHalfTurn = 180.0F; // (THPS4.exe 0x00589308)

// A turn set up from `degrees` over `duration` seconds.
void start_turn(RiderTurning::Turn& turn, maths::X87 degrees, float duration)
{
    turn.duration = duration;
    turn.turned = 0.0F;
    turn.active = true;
    turn.rate = static_cast<float>(degrees / duration * kRadiansPerDegree);
    turn.remaining = static_cast<float>(maths::x87fn::fabs(degrees * kRadiansPerDegree));
    core::at(turn.pad11, 0) = 0;
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kTurnFixedRate)) {
        turn.remaining = static_cast<float>(degrees);
        core::at(turn.pad11, 0) = kFixedRateTurn;
    }
}

// (round PHYS4) A fixed-rate turn's step this frame (THPS4.exe 0x004C5970: (degrees / duration) x frame x pi / 180 on
// the x87, rounded once; THPS3.exe 0x004A5C20 multiplies by pi before the frame - the same product), its time counted;
// its time up, it ends after this step. The step, uncut.
float fixed_rate_step(RiderTurning::Turn& turn, maths::X87 frame)
{
    const auto step = static_cast<float>(maths::X87(turn.remaining) / turn.duration * frame * kPi * kInverse180);
    const auto elapsed = static_cast<float>(frame + turn.turned);
    turn.turned = elapsed;
    if (turn.duration <= elapsed) {
        turn.active = false;
    }
    return step;
}

} // namespace

// 0x00517D40
gsl::owner<ObjectModule*> RiderTurning::fabricate() { return new RiderTurning; }

// (the constructor: inlined in fabricate in the original)
RiderTurning::RiderTurning() { set_kind_tag(kSkaterRotate); }

// 0x00517CC0 (0x00517CF0 the deleting one)
RiderTurning::~RiderTurning() = default;

// 0x00517CD0
void RiderTurning::configure_from_data(script::Struct* /*params*/)
{
    for (int axis = 2; axis >= 0; --axis) {
        core::at(turns_, axis).active = false;
    }
}

// 0x00517D20
void RiderTurning::seal()
{
    core_physics_ = core::down_cast<skater::SkaterPhysicsModule>(entity()->fetch_module(kSkaterCorePhysics));
}

// 0x00517DC0
void RiderTurning::tick_frame()
{
    // NOT ORIGINAL (round BATCH14): the core physics steps the turns in a career whose game did it before the grind
    // test (career_physics.h kTurnsBeforeGrind) - SkaterPhysicsModule::tick_frame, earlier in the component list.
    if (core_physics_ != nullptr && (core_physics_->flag_bits() & kComponentFlagSuspended) == 0U &&
        skater::career_physics::differs(skater::career_physics::EngineDifference::kTurnsBeforeGrind)) {
        return;
    }
    step_turns();
}

// 0x00517DC0's body
void RiderTurning::step_turns()
{
    for (int axis = 0; axis < 3; ++axis) {
        Turn& turn = core::at(turns_, axis);
        if (!turn.active) {
            continue;
        }
        if (fixed_rate(turn)) { // (NOT ORIGINAL, round PHYS4: career_physics.h kTurnFixedRate)
            maths::Mat4 rotation;
            maths::build_axis_angle_matrix(
                rotation, {.axis = axis, .angle = fixed_rate_step(turn, frame_clock::get_slomo_frame_seconds())});
            turn_by(entity()->basis_frame(), rotation);
            turn_by(core_matrix(core_physics_), rotation);
            continue;
        }
        const maths::X87 exact = maths::X87(frame_clock::get_slomo_frame_seconds()) * turn.rate;
        auto step = static_cast<float>(exact);
        auto turned = static_cast<float>(maths::x87fn::fabs(exact) + turn.turned);
        turn.turned = turned;
        if (!(turned < turn.remaining)) {
            // The last step: cut so the turn ends exactly.
            turn.active = false;
            const maths::X87 sign = step < 0.0F ? -1.0 : 1.0;
            step = static_cast<float>(step - ((maths::X87(turned) - turn.remaining) * sign));
        }
        maths::Mat4 rotation;
        maths::build_axis_angle_matrix(rotation, {.axis = axis, .angle = step});
        // (not original: round TWIN19 - the twin's rt= note, the turn's axis and angle as float bits; THUG1's wrapper
        // of 0x00404BB0 from its turn step 0x00577534 writes the same fields)
        if (skater::collision_events::get_on()) {
            skater::collision_events::note_step_field(
                core_physics_, "rt", "ax:" + std::to_string(axis) + ";a:" + skater::collision_events::bits_text(step));
        }
        turn_by(entity()->basis_frame(), rotation);
        turn_by(core_matrix(core_physics_), rotation);
    }
    if (!core::at(turns_, 0).active && !core::at(turns_, 1).active && !core::at(turns_, 2).active) {
        hold_off(true);
    }
}

// 0x00517EA0
int RiderTurning::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* /*script*/)
{
    if (name != kRotate) {
        return 2;
    }
    float duration = 0.0F;
    if (params->fetch_float(kDuration, &duration, 0)) {
        // Over time: the duration in seconds (seconds / second), frames (frames / frame) or ms.
        if (!params->has_bare_flag(kSeconds) && !params->has_bare_flag(kSecond)) {
            if (params->has_bare_flag(kFrames) || params->has_bare_flag(kFrame)) {
                duration = static_cast<float>(maths::X87(duration) * kSecondsPerFrame);
            } else {
                duration = static_cast<float>(maths::X87(duration) * kSecondsPerMs);
            }
        }
        if (params->fetch_float(kX, &core::at(turns_, 0).remaining, 0)) {
            start_turn(core::at(turns_, 0), core::at(turns_, 0).remaining, duration);
        }
        if (params->fetch_float(kY, &core::at(turns_, 1).remaining, 0)) {
            start_turn(core::at(turns_, 1), core::at(turns_, 1).remaining, duration);
        }
        if (params->fetch_float(kZ, &core::at(turns_, 2).remaining, 0)) {
            start_turn(core::at(turns_, 2), core::at(turns_, 2).remaining, duration);
        }
        // To face a node: about y by the angle to it in the skater's plane.
        uint32_t node = 0;
        if (params->read_hash_value(kNode, &node, 0)) {
            maths::Vec4 pos;
            level_nodes::fetch_place(level_nodes::fetch_vertex(node, true), &pos);
            const maths::Vec4& at = entity()->at_point();
            const maths::Vec4 to_node = {.x = pos.x - at.x, .y = pos.y - at.y, .z = pos.z - at.z, .w = pos.w - at.w};
            const maths::X87 radians = maths::get_angle_in_plane(entity()->basis_frame(), to_node, 2, 1);
            // (NOT ORIGINAL, round PHYS4: a fixed-rate career's game converted by 180 / pi - THPS4.exe 0x004D3F4A -
            // into the float degrees it kept)
            const maths::X87 degrees =
                skater::career_physics::differs(skater::career_physics::EngineDifference::kTurnFixedRate)
                    ? maths::X87(static_cast<float>(maths::X87(kDegreesInHalfTurn) / kPi * radians))
                    : maths::X87(static_cast<float>(radians)) * kDegreesPerRadian;
            start_turn(core::at(turns_, 1), degrees, duration);
        }
        hold_off(false);
        return 1;
    }
    // At once.
    float degrees = 0.0F;
    if (params->fetch_float(kX, &degrees, 0)) {
        maths::Mat4 rotation;
        maths::make_pitch_matrix(rotation, static_cast<float>(maths::X87(degrees) * kRadiansPerDegree));
        turn_by(entity()->basis_frame(), rotation);
    } else if (params->fetch_float(kY, &degrees, 0)) {
        entity()->basis_frame().yaw_locally(static_cast<float>(maths::X87(degrees) * kRadiansPerDegree));
    } else if (params->fetch_float(kZ, &degrees, 0)) {
        entity()->basis_frame().roll_in_own_frame(static_cast<float>(maths::X87(degrees) * kRadiansPerDegree));
    } else {
        // Turned round: the at and right rows reversed (their w kept), and the core physics' flag at +0x34C flipped.
        maths::Vec4& at_row = core::at(entity()->basis_frame().row, 2);
        at_row.x = -at_row.x;
        at_row.y = -at_row.y;
        at_row.z = -at_row.z;
        maths::Vec4& right = core::at(entity()->basis_frame().row, 0);
        right.x = -right.x;
        right.y = -right.y;
        right.z = -right.z;
        core_matrix_from_object(core_physics_);
        core_physics_->set_rail_backwards((core_physics_->rail_backwards() != 0U) ? 0 : 1);
        return 1;
    }
    core_matrix_from_object(core_physics_);
    return 1;
}

} // namespace objects
