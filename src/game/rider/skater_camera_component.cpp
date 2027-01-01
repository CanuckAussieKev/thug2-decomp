// The skater camera component's life, parameters and small pieces (0x004F9EB0-0x004FA858), and the skater's
// cleanup-state component (0x004FBD90-0x004FBE76).
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include "game/rider/skater_camera_component.h"
#include "base/core/compiler.h"
#include "game/rider/physics_control.h"
#include "game/rider/career_physics.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <gsl/pointers>

#include "engine/memory/manager.h"
#include "base/maths/mat4.h"
#include "base/maths/rotation_blend.h"
#include "base/maths/vec4.h"
#include "engine/objects/camera_lookaround.h"
#include "engine/objects/camera_util.h"
#include "engine/objects/entity.h"
#include "engine/objects/entity_hub.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/script/names.h"
#include "game/rider/rider.h"
#include "game/rider/walk_camera.h"
#include "engine/sys/stopwatch.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "game/rider/vehicle_sound.h"
#include "game/rider/skater_state.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/maths/trig.h"

namespace objects {

namespace {
constexpr std::size_t kCameraBlockBytes = 0x98;
constexpr float kZoomEaseRate = 0.0625F;
constexpr float kLerpXz = 0.25F;
constexpr float kLerpY = 0.5F;
constexpr float kLookRate = 0.1F;
constexpr int kModeCount = 5;                      // camera modes the player cycles through
constexpr uint32_t kFloatOneBits = std::bit_cast<uint32_t>(1.0F); // 1.0f's bits (compared as bits)

constexpr uint32_t kSkaterCamera = 0x5E43A604;   // skatercamera (the component type)
constexpr uint32_t kCleanupState = 0xD8CC3428;   // SkaterCleanupState (the component type)
constexpr uint32_t kSkaterState = 0x43686585;    // SkaterState (a component)
constexpr uint32_t kPhysicsControl = 0xD9151D4D; // SkaterPhysicsControl (a component)
constexpr uint32_t kSkaterId = 0x4C48DA58;       // (configure_from_data's object id; name not recovered)
constexpr uint32_t kShake = 0x75A516D3;          // (the shake member function; name not recovered)
constexpr uint32_t kSetMode = 0xD7867FFE;        // (the camera mode member function; name not recovered)
constexpr uint32_t kMode = 0x6835B854;           // (its parameter; name not recovered)

// The shake's parameters (the game's strings).
const char* const kDuration = "duration";  // "duration"
const char* const kVertAmp = "vert_amp";   // "vert_amp"
const char* const kHorizAmp = "horiz_amp"; // "horiz_amp"
const char* const kVertVel = "vert_vel";   // "vert_vel"
const char* const kHorizVel = "horiz_vel"; // "horiz_vel"

// The game's constants.
constexpr float kTiltBias = 0.628F;               // 0x0064BB00
constexpr float kTiltScale = 1.5923566818237305F; // 0x0064BAFC
constexpr float kTiltRange = 0.6F;                // 0x006463C4
constexpr float kTiltBase = 0.4F;                 // 0x0064BAF8
constexpr float kZoomedHeight = 3.0F;             // 0x006467A8

// In vert air: the state's +0x30 on, +0x48 and +0x78 off.
bool vert_air(const objects::RiderPoseState* state)
{
    return (state->flag(PoseFlag::kVertAir).on != 0U) && (state->flag(PoseFlag::kLeftVert).on == 0U) &&
           (state->flag(PoseFlag::kAcidDrop).on == 0U);
}

} // namespace

// 0x004F9EB0
bool RiderChaseView::get_look_down()
{
    if (!rider_ref_) {
        return false;
    }
    const objects::RiderPoseState* state = state_ref_;
    if (state->physics_mode() != objects::RiderPoseState::PhysicsMode::kSkating) {
        return false;
    }
    if (state->cur_phase() == 3 || vert_air(state)) {
        return true;
    }
    return state->lip_straight_up() != 0;
}

// 0x004F9F00
void RiderChaseView::apply_shake(maths::Vec4* position, const maths::Mat4* orientation)
{
    const maths::X87 left = shake_left_;
    const maths::X87 fraction = left / shake_length_;
    const maths::X87 across = maths::x87fn::sin(shake_rate_x_ * left * maths::kTwoPi) * shake_amp_x_ * fraction;
    const maths::X87 up = maths::x87fn::sin(shake_rate_y_ * left * maths::kTwoPi) * shake_amp_y_ * fraction;
    const maths::Vec4& row0 = core::at(orientation->row, 0);
    const maths::Vec4& row1 = core::at(orientation->row, 1);
    auto y0 = static_cast<float>(up * row0.y);
    auto z0 = static_cast<float>(up * row0.z);
    auto w0 = static_cast<float>(up * row0.w);
    auto x = static_cast<float>((up * row0.x) + position->x);
    position->x = x;
    const float y = y0 + position->y;
    position->y = y;
    const float z = z0 + position->z;
    position->z = z;
    const float w = w0 + position->w;
    position->w = w;
    auto x1 = static_cast<float>(across * row1.x);
    auto y1 = static_cast<float>(across * row1.y);
    auto z1 = static_cast<float>(across * row1.z);
    position->x = x + x1;
    position->y = y + y1;
    position->z = z + z1;
    position->w = static_cast<float>(w + (across * row1.w));
    const maths::X87 now = shake_left_ - maths::X87(frame_clock::get_slomo_frame_seconds());
    shake_left_ = static_cast<float>(now);
    if (now < 0.0) {
        shake_left_ = 0.0F;
    }
}

// 0x004FA020
void RiderChaseView::fetch_goal(maths::Vec4* out, bool instant)
{
    auto seconds = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    const GameEntity* skater = rider_ref_;
    if (!skater) {
        *out = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
        return;
    }
    const maths::Vec4 position = skater->at_point();
    if (rate_time_ > 0.0F) {
        const maths::X87 left = rate_time_ - maths::X87(seconds);
        rate_time_ = static_cast<float>(left);
        if (left > 0.0) {
            rate_scale_ = static_cast<float>((maths::X87(seconds) * rate_rise_) + rate_scale_);
        } else {
            rate_time_ = 0.0F;
            rate_scale_ = 1.0F;
        }
    } else {
        rate_scale_ = 1.0F;
    }
    objects::RiderPoseState* state = state_ref_;
    float across = 0.0F;
    maths::X87 up = 0.0;
    bool snap = instant;
    if (vert_air(state)) {
        across = static_cast<float>(
            skater::career_physics::camera_blend(static_cast<float>(vert_air_lerp_xz_ * maths::X87(rate_scale_)), seconds));
        up = skater::career_physics::camera_blend(static_cast<float>(halfpipe_up_blend_ * maths::X87(rate_scale_)), seconds);
    } else {
        across =
            static_cast<float>(skater::career_physics::camera_blend(static_cast<float>(lerp_xz_ * maths::X87(rate_scale_)), seconds));
        up = skater::career_physics::camera_blend(static_cast<float>(lerp_y_ * maths::X87(rate_scale_)), seconds);
        state = state_ref_;
        if (state->flag(PoseFlag::kGroundSnapped).on != 0U) {
            up = 1.0;
        }
        if (state->flag(PoseFlag::kWallplanted).on != 0U) {
            snap = true;
        }
    }
    maths::Vec4& target = aim_point_;
    if (snap) {
        target = position;
    } else {
        const float old_y = target.y;
        const float old_z = target.z;
        target.w = 1.0F;
        target.x = static_cast<float>(((maths::X87(position.x) - target.x) * across) + target.x);
        target.y = static_cast<float>(((maths::X87(position.y) - old_y) * up) + old_y);
        target.z = static_cast<float>(((maths::X87(position.z) - old_z) * across) + old_z);
    }
    *out = target;
}

// 0x004FA230
RiderChaseView::ZoomOffsets RiderChaseView::get_zoomed_offsets()
{
    ZoomOffsets offsets{.height = 0.0F, .distance = 0.0F};
    float* height = &offsets.height;
    float* distance = &offsets.distance;
    if (!rider_ref_) {
        return offsets;
    }
    zoom_target_ = 1.0F;
    const objects::RiderPoseState* state = state_ref_;
    if ((vert_zoom_on_ == 0U) && vert_air(state) && (state->in_trick_move() != 0U)) {
        vert_zoom_on_ = 1;
    } else if (!vert_air(state_ref_)) {
        vert_zoom_on_ = 0;
    }
    state = state_ref_;
    if (vert_zoom_on_ != 0U) {
        zoom_target_ = big_air_trick_zoom_;
    } else if (state->cur_phase() == 4) {
        zoom_target_ = rail_zoom_factor_;
    } else if (state->cur_phase() == 3) {
        zoom_target_ = lip_trick_zoom_;
    }
    const FreeLookModule* look_around = free_look_module_;
    if (look_around->turning() && std::bit_cast<uint32_t>(look_around->factor()) != kFloatOneBits) {
        zoom_target_ = static_cast<float>(maths::X87(look_around->factor()) * zoom_target_);
    }
    // (not original, round THPS4DRIFT: or put at once by a look-around factor - career_physics.h kChaseCameraOneProbe)
    const bool at_once = look_around->turning() && std::bit_cast<uint32_t>(look_around->factor()) != kFloatOneBits &&
                         skater::career_physics::differs(skater::career_physics::EngineDifference::kChaseCameraOneProbe);
    const maths::X87 eased =
        at_once ? maths::X87(zoom_target_) : ((maths::X87(zoom_target_) - zoom_) * zoom_ease_rate_) + zoom_;
    zoom_ = static_cast<float>(eased);
    const maths::X87 behind = eased * behind_;
    *distance = static_cast<float>(behind);
    const float tilt = free_look_module_->lean_angle();
    if (tilt < 0.0F) {
        *distance = static_cast<float>(
            (((tilt + maths::X87(kTiltBias)) * kTiltScale * kTiltRange) + kTiltBase) * behind);
    }
    const float above = state_ref_->cur_phase() == 3 ? lip_trick_above_ : above_;
    if (zoom_ < 1.0F) {
        *height = static_cast<float>(((maths::X87(above) - kZoomedHeight) * zoom_) + kZoomedHeight);
    } else {
        *height = above;
    }
    return offsets;
}

// 0x004FA3C0
// (never inlined: inlined into configure_from_data it stops MSVC 14.51 with an internal compiler error at /Ob2)
THUG2_NOINLINE void RiderChaseView::bind_rider(GameEntity* skater)
{
    rider_ref_ = skater;
    if (!skater) {
        state_ref_ = nullptr;
        control_ = nullptr;
        return;
    }
    state_ref_ = core::down_cast<RiderPoseState>(skater->fetch_module(kSkaterState));
    control_ = core::down_cast<RiderBoardPhysics>(rider_ref_->fetch_module(kPhysicsControl));
    instant_frames_ = 3;
}

// 0x004FA420
void RiderChaseView::save_state(WalkCameraState* state)
{
    std::memcpy(&state->orientation, orientation_.data(), sizeof(orientation_));
    core::at(state->orientation.row, 3) = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
    state->target = aim_point_;
    state->turn_cosine_ = turn_cosine_;
    state->zoom = zoom_;
}

// 0x004FA4B0
RiderChaseView::RiderChaseView()
{
    set_kind_tag(kSkaterCamera);
    if (!memory::manager_ready_flag()) {
        memory::ensure_manager();
    }
    void* memory = memory::Hub::get_pull()->carve(kCameraBlockBytes, 1, nullptr);
    // (The interpolator's constructor does nothing: folded with many empty ones at 0x005902E0.)
    arc_blender_ = static_cast<maths::ArcRotationBlender*>(memory);
    zoom_ = 1.0F;
    turn_cosine_ = 1.0F;
    vert_air_lerp_xz_ = 1.0F;
    halfpipe_up_blend_ = 1.0F;
    rider_ref_ = nullptr;
    state_ref_ = nullptr;
    control_ = nullptr;
    zoom_ease_rate_ = kZoomEaseRate;
    lerp_xz_ = kLerpXz;
    lerp_y_ = kLerpY;
    look_rate_ = kLookRate;
}

// 0x004FA5C0
void RiderChaseView::configure_from_data(script::Struct* params)
{
    maths::Mat4& matrix = entity()->basis_frame();
    core::at(matrix.row, 0) = maths::Vec4(1.0F, 0.0F, 0.0F, 0.0F);
    core::at(matrix.row, 1) = maths::Vec4(0.0F, 1.0F, 0.0F, 0.0F);
    core::at(matrix.row, 2) = maths::Vec4(0.0F, 0.0F, 1.0F, 0.0F);
    core::at(matrix.row, 3) = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
    std::memcpy(orientation_.data(), &matrix, sizeof(orientation_));
    uint32_t id = 0;
    params->read_hash_value(kSkaterId, &id, 1);
    bind_rider(core::down_cast<GameEntity>(objects::ObjectHubBase::look_up_entity(id)));
}

// 0x004FA680
int RiderChaseView::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* /*script*/)
{
    if (name == kShake) {
        float duration = 0.0F;
        float vert_amp = 0.0F;
        float horiz_amp = 0.0F;
        float vert_vel = 0.0F;
        float horiz_vel = 0.0F;
        params->fetch_float(kDuration, &duration, 0);
        params->fetch_float(kVertAmp, &vert_amp, 0);
        params->fetch_float(kHorizAmp, &horiz_amp, 0);
        params->fetch_float(kVertVel, &vert_vel, 0);
        params->fetch_float(kHorizVel, &horiz_vel, 0);
        shake_amp_x_ = vert_amp;
        shake_left_ = duration;
        shake_length_ = duration;
        shake_rate_y_ = horiz_vel;
        shake_amp_y_ = horiz_amp;
        shake_rate_x_ = vert_vel;
        return 1;
    }
    if (name == kSetMode) {
        int mode = 0;
        params->fetch_int_value(kMode, &mode, 1);
        change_regime({.mode = mode, .time = 1.0F});
        return 1;
    }
    return 2;
}

// 0x004FA7C0
void RiderChaseView::restore_default_state() { change_regime({.mode = mode_sel_, .time = 1.0F}); }

// NOT ORIGINAL (round PHYS23, D-112): THPS3.exe 0x004BAD80 / THPS4.exe 0x004DC2B0 - the timer the follow rates rise over.
void RiderChaseView::start_rate_reduction(float seconds)
{
    if (seconds > 0.0F) {
        rate_scale_ = 0.0F;
        rate_time_ = seconds;
        rate_rise_ = static_cast<float>(maths::X87(1.0F) / seconds);
        return;
    }
    rate_scale_ = 1.0F;
    rate_time_ = 0.0F;
    rate_rise_ = 0.0F;
}

namespace {

constexpr uint32_t kSkaterCameraModule = 0x5E43A604; // SkaterCamera
constexpr uint32_t kTimeName = 0x906B67BA;           // time
constexpr uint32_t kSkaterObjectType = 0xBAF9B341;   // OBJECT_TYPE_SKATER - the skaters' object type

// NOT ORIGINAL (round PHYS23, port decision D-112): SetSkaterCamLerpReductionTimer time=<seconds> - THPS3's (0x0041CF40)
// and THPS4's (0x00519E40) script command, which THUG2 dropped: on the running skater's camera, the follow rates
// start again from 0 and rise back to 1 over `time` (0: at once - THPS3's Land, THPS4's Skater_GoalInit / bails).
// Nothing when the running object is no skater or has no camera (THPS4 tests its camera; THPS3's skater cast).
bool cfunc_set_skater_cam_lerp_reduction_timer(script::Struct* params, script::Context context)
{
    Entity* object = context ? context.entity().get_pull() : nullptr;
    if (object == nullptr || object->kind_tag() != kSkaterObjectType) {
        return true;
    }
    auto* rider = core::down_cast<Rider>(object);
    auto* camera = static_cast<GameEntity*>(rider->get_skater_camera());
    ObjectModule* module = camera != nullptr ? camera->fetch_module(kSkaterCameraModule) : nullptr;
    if (module == nullptr) {
        return true;
    }
    float time = 0.0F;
    params->fetch_float(kTimeName, &time, 0);
    core::down_cast<RiderChaseView>(module)->start_rate_reduction(time);
    return true;
}

} // namespace

void register_added_camera_commands()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "SetSkaterCamLerpReductionTimer", .function = &cfunc_set_skater_cam_lerp_reduction_timer},
    });
    script::install_script_functions(kFunctions);
}

// 0x004FA7D0
void RiderChaseView::next_mode()
{
    if (mode_sel_ >= kModeCount) {
        return;
    }
    if (++mode_sel_ >= kModeCount) {
        mode_sel_ = 1;
    }
    change_regime({.mode = mode_sel_, .time = 1.0F});
}

// 0x004FA800
gsl::owner<ObjectModule*> RiderChaseView::fabricate() { return new RiderChaseView; }

// --- the cleanup state ---

// 0x004FBD90 (0x004FBDB0 the deleting one)
RiderStateReset::~RiderStateReset() = default;

// 0x004FBDA0
void RiderStateReset::configure_from_data(script::Struct* /*params*/) { state_ref_ = nullptr; }

// 0x004FBDE0
void RiderStateReset::seal() { state_ref_ = entity()->fetch_module(kSkaterState); }

// 0x004FBE00
void RiderStateReset::tick_frame()
{
    GameEntity* skater = entity();
    core::down_cast<Rider>(skater)->update_shadow_light(); // (the original passed the position and matrix: not read)
}

// 0x004FBE20
gsl::owner<ObjectModule*> RiderStateReset::fabricate() { return new RiderStateReset; }

// (the constructor: inlined in fabricate in the original)
RiderStateReset::RiderStateReset() { set_kind_tag(kCleanupState); }

} // namespace objects

namespace objects {} // namespace objects
