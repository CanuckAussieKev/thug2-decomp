// The WalkCamera component (GameObjects::FootView): see walk_camera.h. From the disassembly of
// 0x00524C20-0x00525E3F (and 0x00525F70).

#include "base/maths/x87.h"
#include "game/rider/walk_camera.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <gsl/pointers>

#include "engine/gfx/view_cam.h"
#include "engine/gfx/rt_scene.h"
#include "engine/sys/frame_blend.h"
#include "base/maths/mat4.h"
#include "base/maths/rotation_blend.h"
#include "base/maths/vec4.h"
#include "engine/objects/camera_lookaround.h"
#include "engine/objects/camera_util.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/entity.h"
#include "engine/script/param_struct.h"
#include "game/rider/walk_physics.h"
#include "engine/sys/stopwatch.h"
#include "game/rider/physics_control.h"
#include "game/rider/career_physics.h"
#include "game/rider/skater_state.h"
#include "engine/objects/camera_component.h"
#include "game/rider/skater_camera_component.h"
#include "engine/objects/input_component.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"

namespace objects {

namespace {
constexpr uint32_t kFloatOneBits = std::bit_cast<uint32_t>(1.0F); // 1.0f's bits (compared as bits)

constexpr uint32_t kWalkCamera = 0xC7D37EC2;
constexpr uint32_t kWalk = 0x726E85AA, kSkaterPhysicsControl = 0xD9151D4D, kCameraLookAround = 0x81C7122D,
                   kCamera = 0xC4E311FA, kSkaterCamera = 0x5E43A604, kInput = 0x27D7CD28;
constexpr uint32_t kSkaterId = 0x4C48DA58; // (an object id; the name isn't recovered)
constexpr uint32_t kDrainQueueCmd = 0x73FEBD0F, kReset = 0xD1A485D1;
constexpr uint32_t kParameters = 0x1CDA02AE; // walk_camera_parameters
constexpr uint32_t kLockAngle = 0xB8DA8A73, kFullSlerpSpeed = 0xBCEF6DDA, kMinSlerpSpeed = 0x824349E5,
                   kDpadFullSlerpSpeed = 0x73DA1EC0, kDpadMinSlerpSpeed = 0x0DA5CAD3, kFacingControl = 0xF6F69DC8,
                   kMatrixSlerpRate = 0x0C39B639, kRunSlerpFactor = 0xD25348EB, kControlSlerpFactor = 0xB2DA3C87,
                   kFlushSlerpFactor = 0x7178E048;

constexpr float kDegrees = 0.01745329238474369F;  // 0x00645464
constexpr float kAligned = 0.9900000095367432F;   // 0x00645450
constexpr float kNearHeight = 3.0F;               // 0x006467A8
constexpr float kTiltOffset = 0.628000020980835F; // 0x0064BB00
constexpr float kTiltScale = 1.5923566818237305F; // 0x0064BAFC
constexpr float kTiltRange = 0.6000000238418579F; // 0x006463C4
constexpr float kTiltBase = 0.4000000059604645F;  // 0x0064BAF8


// (round TWIN6CAM) THUG.exe 0x004615D0's constants where they differ (career_physics.h kWalkCameraSettlesCloser /
// kWalkCameraSwingRounded): the alignment the double 0x0062FEF0, degrees the double 0x0062D610
constexpr double kSourceAligned = 0.9998999834060669;
constexpr double kSourceDegrees = 0.017453293005625408;

bool source_settle()
{
    return skater::career_physics::differs(skater::career_physics::EngineDifference::kWalkCameraSettlesCloser);
}
bool source_swing()
{
    return skater::career_physics::differs(skater::career_physics::EngineDifference::kWalkCameraSwingRounded);
}

// The right stick's turn of the facing (0x00525468-): the sine rounded to float: x' = z * sin + cos * x,
// z' = -(sin * x) + z * cos.
// (the facing's x and z turned; its y and w kept)
// (not original, round TWIN6CAM: with kWalkCameraSwingRounded THUG.exe 0x0042F6D0's - the angle passed as a float, the
// cosine stored too)
void turn_by_stick(maths::X87 angle, maths::Vec4* facing)
{
    float* x = &facing->x;
    float* z = &facing->z;
    const bool source = source_swing();
    if (source) {
        angle = static_cast<float>(angle);
    }
    const maths::X87 sine = static_cast<float>(maths::x87fn::sin(angle));
    maths::X87 cosine = maths::x87fn::cos(angle);
    if (source) {
        cosine = static_cast<float>(cosine);
    }
    const maths::X87 old_x = *x;
    const maths::X87 old_z = *z;
    *x = static_cast<float>((old_z * sine) + (cosine * old_x));
    *z = static_cast<float>((old_z * cosine) - (sine * old_x));
}

// NOT ORIGINAL (round TWIN6CAM) - THUG.exe 0x004610A0, lerp_by_range with every step stored as a float
// (kWalkCameraSwingRounded): the differences, the fraction, each part and each sum.
maths::Vec4 lerp_by_range_source(const maths::Vec4& a, const maths::Vec4& b, float value, float low, float high)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float dz = b.z - a.z;
    const float dw = b.w - a.w;
    const auto fraction = static_cast<float>((maths::X87(value) - low) / (maths::X87(high) - low));
    return {.x = a.x + static_cast<float>(maths::X87(dx) * fraction),
            .y = static_cast<float>(maths::X87(dy) * fraction) + a.y,
            .z = a.z + static_cast<float>(maths::X87(dz) * fraction),
            .w = static_cast<float>(maths::X87(dw) * fraction) + a.w};
}

// NOT ORIGINAL (round TWIN6CAM) - THUG.exe 0x004615D0's test that the camera looks where it should
// (kWalkCameraSettlesCloser, 0x00461A71-0x00461AEB): each row's dot product stored as a float (the first x + y + z, the
// second y + x + z, the third 0x00402110's y + x + z) and above the double 0.99989998.
bool settled_source(const maths::Mat4& look, const maths::Mat4& matrix)
{
    const maths::Vec4& l0 = core::at(look.row, 0);
    const maths::Vec4& m0 = core::at(matrix.row, 0);
    const maths::Vec4& l1 = core::at(look.row, 1);
    const maths::Vec4& m1 = core::at(matrix.row, 1);
    const maths::Vec4& l2 = core::at(look.row, 2);
    const maths::Vec4& m2 = core::at(matrix.row, 2);
    const auto right = static_cast<float>(((maths::X87(l0.x) * m0.x) + (maths::X87(l0.y) * m0.y)) +
                                          (maths::X87(l0.z) * m0.z));
    if (!(right > kSourceAligned)) {
        return false;
    }
    const auto up = static_cast<float>(((maths::X87(m1.y) * l1.y) + (maths::X87(l1.x) * m1.x)) +
                                       (maths::X87(m1.z) * l1.z));
    if (!(up > kSourceAligned)) {
        return false;
    }
    const auto at = static_cast<float>(((maths::X87(l2.y) * m2.y) + (maths::X87(l2.x) * m2.x)) +
                                       (maths::X87(l2.z) * m2.z));
    return at > kSourceAligned;
}

} // namespace

// 0x00524D70
maths::Vec4* lerp_by_range(maths::Vec4* out, const maths::Vec4* a, const maths::Vec4* b, float value, float low,
                           float high)
{
    const maths::X87 dx = maths::X87(b->x) - a->x;
    const maths::X87 dy = maths::X87(b->y) - a->y;
    const float dz = b->z - a->z;
    const float dw = b->w - a->w;
    auto fraction = static_cast<float>((maths::X87(value) - low) / (maths::X87(high) - low));
    auto sx = static_cast<float>(dx * fraction);
    const maths::X87 sy = dy * fraction;
    const float sz = dz * fraction;
    const float sw = dw * fraction;
    const float x = sx + a->x;
    auto y = static_cast<float>(sy + a->y);
    const float z = sz + a->z;
    const float w = sw + a->w;
    out->w = w;
    out->x = x;
    out->y = y;
    out->z = z;
    return out;
}

// 0x00525DC0
gsl::owner<ObjectModule*> FootView::fabricate() { return new FootView; }

// (the constructor: inlined in fabricate in the original)
FootView::FootView()
{
    set_kind_tag(kWalkCamera);
    aim_point_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
}

// 0x00524C20 (0x00524F20 the deleting one)
FootView::~FootView() = default;

// 0x00524C50
void FootView::bind_rider(GameEntity* skater)
{
    if (!skater) {
        skater_ = nullptr;
        walk_ = nullptr;
        physics_control_ = nullptr;
        return;
    }
    skater_ = skater;
    walk_ = core::down_cast<FootMovement>(skater->fetch_module(kWalk));
    physics_control_ = core::down_cast<RiderBoardPhysics>(skater_->fetch_module(kSkaterPhysicsControl));
}

// 0x00524F50
void FootView::configure_from_data(script::Struct* params)
{
    uint32_t id = 0;
    params->read_hash_value(kSkaterId, &id, 1);
    bind_rider(core::down_cast<GameEntity>(objects::EntityHub::look_up_entity(id)));
    turn_cosine_ = 1.0F;
    zoom_ = 1.0F;
    orientation_ = entity()->basis_frame();
}

// 0x00524FB0
void FootView::seal()
{
    free_look_ = core::down_cast<FreeLookModule>(entity()->fetch_module(kCameraLookAround));
    viewer_ = core::down_cast<ViewpointModule>(entity()->fetch_module(kCamera));
    skater_camera_ = core::down_cast<RiderChaseView>(entity()->fetch_module(kSkaterCamera));
}

// 0x00524C30
void FootView::reset_now()
{
    snap_next_ = true;
    tick_frame();
    snap_next_ = false;
}

// 0x005250A0
void FootView::apply_queued_change()
{
    flush_ = true;
    walk_->set_locked_to_heading(true);
    free_look_->set_heading(0.0F);
    free_look_->set_lean_angle(0.0F);
    free_look_->factor() = 1.0F;
    free_look_->assign_locked(false);
}

// 0x00525D40
int FootView::invoke_method_by_name(uint32_t name, script::Struct* /*params*/, script::Script* /*script*/)
{
    if (name == kDrainQueueCmd) {
        apply_queued_change();
        return 1;
    }
    if (name == kReset) {
        reset_now();
        return 1;
    }
    return 2;
}

// 0x00525F70
void FootView::change_forced_heading(const maths::Vec4* facing, float rate)
{
    override_ = true;
    forced_heading_ = *facing;
    override_rate_ = rate;
}

// 0x00525060
void FootView::save_state(WalkCameraState* state)
{
    state->orientation = orientation_;
    state->target = aim_point_;
    state->turn_cosine_ = turn_cosine_;
    state->zoom = zoom_;
}

// 0x00524FF0
void FootView::restore_state(const WalkCameraState* state)
{
    aim_point_ = state->target;
    orientation_ = state->orientation;
    turn_cosine_ = state->turn_cosine_;
    zoom_ = state->zoom;
    flush_ = false;
    walk_->set_locked_to_heading(false);
    instant_frames_ = 0;
    free_look_->set_heading(0.0F);
    free_look_->assign_locked(false);
    override_ = false;
}

// 0x00524EF0
float FootView::get_param(uint32_t name)
{
    float value = 0.0F; // (the original's is uninitialised: the value is asserted)
    script::read_sub_struct(kParameters)->fetch_float(name, &value, 1);
    return value;
}

// 0x005250E0
void FootView::fetch_goal(maths::Vec4* out, bool instant)
{
    if (instant) {
        aim_point_ = skater_->at_point();
    } else {
        auto across = static_cast<float>(
            skater::career_physics::camera_blend(skater_camera_->lerp_xz(), static_cast<float>(frame_clock::get_slomo_frame_seconds())));
        auto up = static_cast<float>(
            skater::career_physics::camera_blend(skater_camera_->lerp_y(), static_cast<float>(frame_clock::get_slomo_frame_seconds())));
        const maths::Vec4& skater = skater_->at_point();
        const float x = aim_point_.x;
        const float y = aim_point_.y;
        const float z = aim_point_.z;
        aim_point_.w = 1.0F;
        aim_point_.x = static_cast<float>(((maths::X87(skater.x) - x) * across) + x);
        aim_point_.y = static_cast<float>(((maths::X87(skater.y) - y) * up) + y);
        aim_point_.z = static_cast<float>(((maths::X87(skater.z) - z) * across) + z);
    }
    *out = aim_point_;
}

// 0x00524CB0
FootView::ZoomOffsets FootView::get_zoomed_offsets()
{
    ZoomOffsets offsets{.height = 0.0F, .distance = 0.0F};
    float* height = &offsets.height;
    float* distance = &offsets.distance;
    float factor = 1.0F;
    uint32_t factor_bits = 0;
    std::memcpy(&factor_bits, &free_look_->factor(), 4);
    if (free_look_->turning() && factor_bits != kFloatOneBits) {
        factor = free_look_->factor();
    }
    const maths::X87 zoom = ((maths::X87(factor) - zoom_) * skater_camera_->zoom_ease_rate()) + zoom_;
    zoom_ = static_cast<float>(zoom);
    const maths::X87 behind = zoom * skater_camera_->behind();
    *distance = static_cast<float>(behind);
    const float tilt = free_look_->lean_angle();
    if (tilt < 0.0F) {
        *distance = static_cast<float>(
            ((((maths::X87(tilt) + kTiltOffset) * kTiltScale) * kTiltRange) + kTiltBase) * behind);
    }
    const float above = skater_camera_->above();
    if (zoom_ < 1.0F) {
        *height = static_cast<float>(((maths::X87(above) - kNearHeight) * zoom_) + kNearHeight);
    } else {
        *height = above;
    }
    return offsets;
}

// With the stick still and the skater turned away by more than the lock angle, the facing swung toward the
// skater's (slerped by its speed between the two slerp speeds, or all the way).
void FootView::swing_facing(maths::Vec4& facing, const maths::Vec4& skater_facing, float turn)
{
    bool swing = false;
    if (turn == 0.0F && source_swing()) {
        swing_facing_source(facing, skater_facing, swing);
    } else if (turn == 0.0F) {
        auto cosine = static_cast<float>((maths::X87(skater_facing.x) * facing.x) +
                                         (maths::X87(skater_facing.z) * facing.z) +
                                         (maths::X87(skater_facing.y) * facing.y));
        if (!(maths::x87fn::cos(maths::X87(get_param(kLockAngle)) * kDegrees) > cosine)) {
            float full = 0.0F;
            float least = 0.0F;
            if (!walk_->using_dpad()) {
                full = get_param(kFullSlerpSpeed);
                least = get_param(kMinSlerpSpeed);
            } else {
                full = get_param(kDpadFullSlerpSpeed);
                least = get_param(kDpadMinSlerpSpeed);
            }
            const maths::Vec4& velocity = skater_->vel();
            const maths::X87 speed = maths::x87fn::sqrt((maths::X87(velocity.x) * velocity.x) +
                                           (maths::X87(velocity.z) * velocity.z));
            auto speed_f = static_cast<float>(speed);
            if (!(speed < full)) {
                swing = true;
            } else if (speed_f > least) {
                maths::Vec4 lerped{};
                facing = *lerp_by_range(&lerped, &facing, &skater_facing, speed_f, least, full);
                facing.make_unit();
            }
        }
    }
    if (swing || snap_next_) {
        facing = skater_facing;
    }
}

// NOT ORIGINAL (round TWIN6CAM) - THUG.exe 0x004615D0's swing (kWalkCameraSwingRounded, 0x00461703-0x00461847): the
// facings' dot (y + x + z) and the lock angle's cosine (the angle x the double degrees, stored; its cosine stored)
// stored as floats; within the lock angle the walker's flat speed (x^2 + z^2 stored, its square root stored) from
// full_slerp_speed swings all the way (`swing`), above min_slerp_speed it lerps (0x004610A0) and makes the facing unit.
void FootView::swing_facing_source(maths::Vec4& facing, const maths::Vec4& skater_facing, bool& swing)
{
    const auto cosine = static_cast<float>(((maths::X87(skater_facing.y) * facing.y) +
                                            (maths::X87(skater_facing.x) * facing.x)) +
                                           (maths::X87(skater_facing.z) * facing.z));
    const auto lock = static_cast<float>(maths::X87(get_param(kLockAngle)) * kSourceDegrees);
    const auto lock_cosine = static_cast<float>(maths::x87fn::cos(maths::X87(lock)));
    if (cosine < lock_cosine) {
        return;
    }
    float full = 0.0F;
    float least = 0.0F;
    if (!walk_->using_dpad()) {
        full = get_param(kFullSlerpSpeed);
        least = get_param(kMinSlerpSpeed);
    } else {
        full = get_param(kDpadFullSlerpSpeed);
        least = get_param(kDpadMinSlerpSpeed);
    }
    const maths::Vec4& velocity = skater_->vel();
    const auto square = static_cast<float>((maths::X87(velocity.x) * velocity.x) + (maths::X87(velocity.z) * velocity.z));
    const auto speed = static_cast<float>(maths::x87fn::sqrt(maths::X87(square)));
    if (!(full > speed)) {
        swing = true;
    } else if (least < speed) {
        facing = lerp_by_range_source(facing, skater_facing, speed, least, full);
        facing.make_unit();
    }
}

// 0x005251D0
void FootView::tick_frame()
{
    if (!skater_) {
        return;
    }
    if (physics_control_ && (physics_control_->pose()->in_vehicle() != 0U)) {
        entity()->composite_flags() |= kCompositeFlagPaused;
        return;
    }
    if ((skater_->composite_flags() & kCompositeFlagTeleported) != 0U) {
        instant_frames_ = 3;
        frame_blend::note_cut(); // (not original: [Graphics] max_fps blends nothing across the teleport)
    }
    bool instant = false;
    if (instant_frames_ > 0) {
        --instant_frames_;
        instant = true;
    } else {
        instant = snap_next_;
    }
    viewer_->view_camera()->remember_prev_pos();
    auto frame = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    const float turn = core::at(core::down_cast<PadInputModule>(entity()->fetch_module(kInput))->pad_primary().scaled_stick(), 0);
    entity()->basis_frame() = orientation_;

    // Where to look: along the camera's flat facing, swung round to the skater's.
    const maths::Vec4& at = core::at(entity()->basis_frame().row, 2);
    maths::Vec4 facing = {.x = -at.x, .y = 0.0F, .z = -at.z, .w = -at.w};
    facing.make_unit();
    const maths::Vec4& skater_at = core::at(skater_->basis_frame().row, 2);
    maths::Vec4 skater_facing = {.x = skater_at.x, .y = 0.0F, .z = skater_at.z, .w = skater_at.w};
    skater_facing.make_unit();
    if (flush_) {
        facing = skater_facing;
    } else {
        swing_facing(facing, skater_facing, turn);
    }
    if (!(turn == 0.0F) && !flush_) {
        turn_by_stick(maths::X87(get_param(kFacingControl)) * turn, &facing);
    }
    if (override_) {
        const float x = forced_heading_.x;
        facing.y = forced_heading_.y;
        facing.z = forced_heading_.z;
        facing.w = forced_heading_.w;
        const maths::X87 heading = free_look_->heading();
        auto sine = static_cast<float>(maths::x87fn::sin(heading));
        auto cosine = static_cast<float>(maths::x87fn::cos(heading));
        const float z = facing.z;
        auto turned_z = static_cast<float>(-(maths::X87(sine) * x) + (maths::X87(z) * cosine));
        facing.x = static_cast<float>((maths::X87(z) * sine) + (maths::X87(cosine) * x));
        facing.z = turned_z;
    }

    // The orientation that looks along it, tilted down; its right and at rows negated.
    maths::Mat4 look{};
    core::at(look.row, 0) = {.x = facing.z, .y = 0.0F, .z = -facing.x, .w = 1.0F};
    core::at(look.row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 1.0F};
    core::at(look.row, 2) = facing;
    core::at(look.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    maths::Mat4 tilt{};
    maths::make_pitch_matrix(tilt, free_look_->lean_angle() + skater_camera_->lean_angle());
    maths::matrix_multiply(&look, &tilt, &look);
    core::at(look.row, 0) = {.x = -core::at(look.row, 0).x, .y = -core::at(look.row, 0).y, .z = -core::at(look.row, 0).z, .w = -core::at(look.row, 0).w};
    core::at(look.row, 2) = {.x = -core::at(look.row, 2).x, .y = -core::at(look.row, 2).y, .z = -core::at(look.row, 2).z, .w = -core::at(look.row, 2).w};
    const maths::Vec4 skater_up = core::at(skater_->basis_frame().row, 1);
    maths::Mat4& matrix = entity()->basis_frame();
    if (instant) {
        matrix = look;
    } else {
        auto aligned = [](const maths::Vec4& a, const maths::Vec4& b) {
            return (maths::X87(a.z) * b.z) + (maths::X87(a.y) * b.y) +
                       (maths::X87(a.x) * b.x) >
                   kAligned;
        };
        // (not original, round TWIN6CAM: THUG.exe's closer test with kWalkCameraSettlesCloser - settled_source)
        const bool settled =
            source_settle() ? settled_source(look, matrix)
                            : (aligned(core::at(look.row, 0), core::at(matrix.row, 0)) &&
                               aligned(core::at(look.row, 1), core::at(matrix.row, 1)) &&
                               aligned(core::at(look.row, 2), core::at(matrix.row, 2)));
        if (settled) {
            if (flush_) {
                flush_ = false;
                walk_->set_locked_to_heading(false);
            }
        } else {
            // Slerped toward it: at matrix_slerp_rate, faster running (and twice that hanging or climbing), with
            // the stick, flushing; an override's own rate.
            const maths::ArcRotationBlender slerp(matrix, look);
            float base = 0.0F;
            script::read_sub_struct(kParameters)->fetch_float(kMatrixSlerpRate, &base, 1);
            float rate = base;
            if (walk_->running()) {
                rate = static_cast<float>(maths::X87(get_param(kRunSlerpFactor)) * base);
            }
            const int state = walk_->get_state();
            if (state == 4 || state == 3) {
                rate = rate + rate;
            }
            if (!(turn == 0.0F) && !flush_) {
                const float control = get_param(kControlSlerpFactor);
                rate = static_cast<float>(maths::X87(control) * maths::x87fn::fabs(turn) * rate);
            }
            if (flush_) {
                walk_->set_locked_to_heading(true);
                rate = static_cast<float>(maths::X87(get_param(kFlushSlerpFactor)) * rate);
            }
            if (override_) {
                if (flush_) {
                    const float flush = get_param(kFlushSlerpFactor);
                    rate = static_cast<float>(maths::X87(get_param(kMatrixSlerpRate)) * flush);
                } else {
                    rate = override_rate_;
                }
            }
            slerp.fetch_mat(matrix, static_cast<float>(skater::career_physics::camera_blend(rate, frame)));
            const maths::Vec4& now = core::at(matrix.row, 2);
            const maths::Vec4& before = core::at(orientation_.row, 2);
            turn_cosine_ =
                static_cast<float>((maths::X87(now.z) * before.z) + (maths::X87(now.y) * before.y) +
                                   (maths::X87(now.x) * before.x));
        }
    }
    orientation_ = matrix;

    // Where to be: behind and above the point followed, looking at a point above the skater.
    maths::Vec4 target{};
    fetch_goal(&target, instant);
    const ZoomOffsets offsets = get_zoomed_offsets();
    const float height = offsets.height;
    const float distance = offsets.distance;
    const maths::X87 up_x = maths::X87(skater_up.x) * height;
    const maths::X87 up_y = maths::X87(skater_up.y) * height;
    const maths::X87 up_z = maths::X87(skater_up.z) * height;
    const maths::X87 up_w = maths::X87(skater_up.w) * height;
    auto up_xf = static_cast<float>(up_x);
    auto up_zf = static_cast<float>(up_z);
    auto up_wf = static_cast<float>(up_w);
    const maths::Vec4& look_at = core::at(matrix.row, 2);
    const maths::X87 back_x = maths::X87(distance) * look_at.x;
    const maths::X87 back_y = maths::X87(distance) * look_at.y;
    const float back_z = distance * look_at.z;
    const float back_w = distance * look_at.w;
    auto step_x = static_cast<float>(back_x + up_xf);
    auto step_y = static_cast<float>(back_y + up_y);
    const maths::X87 step_z = back_z + up_z;
    const maths::X87 step_w = maths::X87(back_w) + up_wf;
    target.x = step_x + target.x;
    target.y = target.y + step_y;
    target.z = static_cast<float>(target.z + step_z);
    target.w = static_cast<float>(target.w + step_w);
    const maths::Vec4& skater_pos = skater_->at_point();
    const maths::Vec4 focus = {.x = up_xf + skater_pos.x, .y = static_cast<float>(up_y + skater_pos.y), .z = up_zf + skater_pos.z,
                               .w = up_wf + skater_pos.w};

    maths::Mat4 aim{};
    maths::Vec4& aim_at = core::at(aim.row, 2);
    aim_at = {.x = focus.x - target.x, .y = focus.y - target.y, .z = focus.z - target.z, .w = focus.w - target.w};
    aim_at.make_unit();
    const maths::Vec4 up = core::at(matrix.row, 1);
    maths::Vec4& right = core::at(aim.row, 0);
    right = {.x = static_cast<float>((maths::X87(up.y) * aim_at.z) - (maths::X87(up.z) * aim_at.y)),
             .y = static_cast<float>((maths::X87(up.z) * aim_at.x) - (maths::X87(up.x) * aim_at.z)),
             .z = static_cast<float>((maths::X87(up.x) * aim_at.y) - (maths::X87(up.y) * aim_at.x)),
             .w = 0.0F};
    right.make_unit();
    maths::Vec4& aim_up = core::at(aim.row, 1);
    aim_up = {
        .x = static_cast<float>((maths::X87(right.z) * aim_at.y) - (maths::X87(right.y) * aim_at.z)),
        .y = static_cast<float>((maths::X87(right.x) * aim_at.z) - (maths::X87(right.z) * aim_at.x)),
        .z = static_cast<float>((maths::X87(right.y) * aim_at.x) - (maths::X87(right.x) * aim_at.y)),
        .w = 0.0F};
    aim_up.make_unit();
    core::at(matrix.row, 0) = {.x = -right.x, .y = -right.y, .z = -right.z, .w = -right.w};
    core::at(matrix.row, 1) = aim_up;
    core::at(matrix.row, 2) = {.x = -aim_at.x, .y = -aim_at.y, .z = -aim_at.z, .w = -aim_at.w};
    core::at(matrix.row, 0).w = 0.0F;
    core::at(matrix.row, 1).w = 0.0F;
    core::at(matrix.row, 2).w = 0.0F;
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};

    // The collision check pulls the camera toward the point `distance` ahead of it (and the walk's offset).
    const maths::X87 ahead_x = maths::X87(distance) * core::at(matrix.row, 2).x;
    const maths::X87 ahead_y = maths::X87(distance) * core::at(matrix.row, 2).y;
    const float ahead_z = distance * core::at(matrix.row, 2).z;
    const float ahead_w = distance * core::at(matrix.row, 2).w;
    const maths::Vec4 clear = {.x = static_cast<float>(target.x - ahead_x), .y = static_cast<float>(target.y - ahead_y),
                               .z = target.z - ahead_z, .w = target.w - ahead_w};
    maths::Vec4 offset{};
    walk_->get_camera_offset(&offset);
    const maths::Vec4 pull = {.x = clear.x + offset.x, .y = clear.y + offset.y, .z = clear.z + offset.z, .w = clear.w + offset.w};
    avoid_camera_collisions(&target, &matrix, &pull, &focus, true, true);
    target.w = 1.0F;
    entity()->at_point() = target;
    // (not original: the point looked at - above the skater - is the rain's and the snow's focus, engine/gfx/rt_scene.h)
    render::rt::note_focus_point({focus.x, focus.y, focus.z}, {target.x, target.y, target.z});
    if (instant) {
        viewer_->view_camera()->remember_prev_pos();
    }
    skater_camera_->set_skater_matrix(matrix);
}

} // namespace objects
