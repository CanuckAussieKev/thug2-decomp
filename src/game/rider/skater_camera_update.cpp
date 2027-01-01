// The skater camera component's frame (0x004FA860): where it looks (built from the skater's state), slerped
// toward that, then placed behind and above the skater and kept clear of the world.
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "engine/gfx/view_cam.h"
#include "engine/gfx/rt_scene.h"
#include "engine/sys/frame_blend.h"
#include "base/maths/mat4.h"
#include "base/maths/rotation_blend.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/camera_lookaround.h"
#include "engine/objects/camera_util.h"
#include "engine/objects/entity.h"
#include "engine/script/param_struct.h"
#include "game/rider/career_physics.h"
#include "game/rider/rider.h"
#include "game/rider/skater_camera_component.h"
#include "engine/sys/stopwatch.h"
#include "game/rider/core_physics.h"
#include "engine/objects/movable_contact.h"
#include "game/rider/skater_state.h"
#include "game/rider/physics_control.h"
#include "engine/objects/camera_component.h"
#include "engine/objects/game_hooks.h"
#include "engine/objects/movie_manager.h"
#include "game/rider/balance_trick.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/render/coll_obj.h"
#include "base/maths/trig.h"

namespace objects {

namespace {
constexpr float kBalanceRollScale = 0.00012783174F;
constexpr float kAirTiltRate = 0.011635667F;
constexpr float kTiltRecovery = 0.046542667F;
constexpr float kLipTurnFactor = 2.0F;
constexpr int kShiftCountMask = 31;                // a left shift's count: the low 5 bits
constexpr float kSettleDivisor = 6.0F;
// NOT ORIGINAL grouping - skater_camera_update.cpp's state (the original's globals). Made on first use, never destroyed
// (skater_camera_update_state()).
struct SkaterCameraUpdateState {
    float balance_roll_scale_{-kBalanceRollScale};
    float air_tilt_rate_{kAirTiltRate};
    float tilt_recovery_{kTiltRecovery};
    float lip_turn_{};
};

SkaterCameraUpdateState& skater_camera_update_state()
{
    static core::NoDestroy<SkaterCameraUpdateState> state;
    return state.get();
}

constexpr uint32_t kCamera = 0xC4E311FA;       // Camera (a component)
constexpr uint32_t kCorePhysics = 0x5BD63B29;  // SkaterCorePhysics (a component)
constexpr uint32_t kBalanceTrick = 0x589E5FB3; // SkaterBalanceTrick (a component)
constexpr uint32_t kHideFlagBit = 0x16B8E4CB;  // (a script value: the skater's script flag hidden by a lip view)

// The game's constants (and tunable globals).
constexpr float kTurnedAngle = 0.02F;         // 0x006492BC
constexpr float kSlowHorizontal = 0.1F;       // 0x00645D74
constexpr float kAirLookDown = 0.7F;          // 0x0064B2C8
constexpr float kGroundLookDown = 0.8F;       // 0x0064BB44
constexpr float kFramesPerSecond = 60.0F;     // 0x00645EA0
constexpr uint32_t kAirTiltMax = 0x3EB2B94E;  // (float bits: about 0.349, 20 degrees)
constexpr float kAirTiltMaxValue = 0.3490700125694275F;
constexpr float kAligned = 0.9999F;            // 0x0064B7F4
constexpr float kCosineDecay = 0.9998F;        // 0x0064BB40
constexpr float kLipBack = 3.0F;               // 0x006467A8
constexpr float kLipReach = 72.0F;             // 0x00646244
constexpr float kHalfPi = 1.5707963705062866F; // 0x3FC90FDB
float& balance_roll_scale() { return skater_camera_update_state().balance_roll_scale_; }
float& air_tilt_rate() { return skater_camera_update_state().air_tilt_rate_; }
float& tilt_recovery() { return skater_camera_update_state().tilt_recovery_; }
float& lip_turn() { return skater_camera_update_state().lip_turn_; }

bool vert_air(const objects::RiderPoseState* state)
{
    return (state->flag(PoseFlag::kVertAir).on != 0U) && (state->flag(PoseFlag::kLeftVert).on == 0U) &&
           (state->flag(PoseFlag::kAcidDrop).on == 0U);
}

maths::Mat4* skater_display_matrix(GameEntity* skater) { return core::down_cast<Rider>(skater)->get_draw_matrix(); }
// D3DXMatrixMultiply (the library's, 0x005BFA8C): out = a * b.
void get_multiply(maths::Mat4* out, const maths::Mat4* a, const maths::Mat4* b) { maths::matrix_multiply(out, a, b); }

// a x b (the original's cross product, inlined: each component a difference of two products) into `out`; w 0.
void perpendicular(maths::Vec4& out, const maths::Vec4& a, const maths::Vec4& b)
{
    const maths::X87 x = (maths::X87(a.y) * b.z) - (maths::X87(a.z) * b.y);
    const maths::X87 y = (maths::X87(a.z) * b.x) - (maths::X87(a.x) * b.z);
    const maths::X87 z = (maths::X87(a.x) * b.y) - (maths::X87(a.y) * b.x);
    out.w = 0.0F;
    out.x = static_cast<float>(x);
    out.y = static_cast<float>(y);
    out.z = static_cast<float>(z);
}

// The rows' agreement: (z * z' + y * y') + x * x'.
maths::X87 dot_zyx(const maths::Vec4& a, const maths::Vec4& b)
{
    return ((maths::X87(a.z) * b.z) + (maths::X87(a.y) * b.y)) + (maths::X87(a.x) * b.x);
}

// The local skater's matrix the chase camera turns with: its drawn one - or, NOT ORIGINAL (round THPS4DRIFT), the one
// its update began with (career_physics.h kChaseCameraLastDrawnMatrix), unless the component that notes it is held (the
// physics paused: the matrix stands still).
const maths::Mat4& seen_matrix(GameEntity* skater)
{
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kChaseCameraLastDrawnMatrix)) {
        constexpr uint32_t kTrick = 0x270F56E1; // Trick
        const ObjectModule* trick = skater->fetch_module(kTrick);
        const maths::Mat4& began = skater::career_physics::update_start_display();
        if (trick != nullptr && (trick->flag_bits() & objects::kComponentFlagSuspended) == 0U &&
            core::at(began.row, 1) != maths::Vec4{}) {
            return began;
        }
    }
    return *skater_display_matrix(skater);
}

// NOT ORIGINAL (round THPS4DRIFT) - THPS4.exe 0x004DBB16-0x004DBCDB (career_physics.h kChaseCameraOneProbe): the camera
// at `position`, `distance` behind `focus`, put at 0.9 of the way to what is between them, no nearer than 11.9.
bool one_probe()
{
    return skater::career_physics::differs(skater::career_physics::EngineDifference::kChaseCameraOneProbe);
}
void pull_in_by_one_probe(maths::Vec4& position, const maths::Vec4& focus, float distance)
{
    render::ProbeRay probe;
    probe.set_excluded({.ignore = render::FaceFlag::kCameraPasses, .require = render::kNoFaceFlags});
    if (probe.get_collision_along(&focus, &position, true) != 0) {
        position = pulled_short_of_hit(position, focus, distance, probe.reach());
    }
}

} // namespace

// 0x004FA860
void RiderChaseView::tick_frame()
{
    auto* skater = rider_ref_;
    if (!skater) {
        return;
    }
    const RiderBoardPhysics* control = control_;
    if (control && (control->pose()->in_vehicle() != 0U)) {
        // Driving: the camera object not updated.
        entity()->composite_flags() |= 1;
        return;
    }
    auto* camera_component = entity()->fetch_module(kCamera);
    bool instant = false;
    if (((rider_ref_->composite_flags() >> 3) & 1) != 0U) {
        instant = true;
        instant_frames_ = 3;
        frame_blend::note_cut(); // (not original: [Graphics] max_fps blends nothing across the teleport)
    }
    if (instant_frames_ > 0) {
        --instant_frames_;
        instant = true;
    }
    auto seconds = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    update_lerps();
    gfx::ViewCam* camera = core::down_cast<ViewpointModule>(camera_component)->view_camera().get();
    camera->remember_prev_pos();
    maths::Mat4& view = camera_component->entity()->basis_frame();
    std::memcpy(&view, orientation_.data(), sizeof(orientation_));
    const float last_facing_z = core::at(view.row, 2).z;
    const float last_facing_y = core::at(view.row, 2).y;
    const float last_facing_x = core::at(view.row, 2).x;
    const objects::RiderPoseState* state = state_ref_;
    const int physics_state = state->cur_phase();

    ChaseFrame chase{.physics_state = physics_state,
                     .instant = instant,
                     .seconds = seconds,
                     .last_facing_z_ = last_facing_z,
                     .last_facing_y_ = last_facing_y,
                     .last_facing_x_ = last_facing_x};
    maths::Mat4 orient{};
    follow_skater(orient, chase);
    ease_roll(chase);

    // The up for the offsets: the orientation's (off the ground), else the state's ground normal (+0xF8).
    const maths::Vec4 up = physics_state != 0 ? core::at(orient.row, 1) : state->drawn_normal();

    chase.up = up;
    face_velocity(orient, chase);
    if ((rider_ref_->is_local_skater() != 0U) && (state_ref_->flag(PoseFlag::kFromAcidDrop).on != 0U)) {
        auto* physics = core::down_cast<skater::SkaterPhysicsModule>(rider_ref_->fetch_module(kCorePhysics));
        orient = physics->drop_matrix();
    }

    tilt_and_turn(orient, chase);
    look_along_lip(orient, chase);
    slerp_view(view, orient, chase);
    std::memcpy(orientation_.data(), &view, sizeof(orientation_));

    place_view(view, chase, camera_component);
    // NOT ORIGINAL (round T3CHEATS2): THPS3's first-person cheat (career_physics.h SourceCheat - 0x004A7CF0, after its
    // chase camera): the view the skater's drawn matrix (THUG2's view looks along -row 2, right -row 0), at the
    // skater's position + up x 72 + facing x 24. The chase's own state (orientation_) runs on underneath. (D-90, round
    // T3CHEATS3) Not while the skater's camera plays a camera animation: THPS3's skater camera mode 0xE is the one its
    // PlaySkaterCamAnim (0x0041CBC0 -> 0x004BA6D0, which sets +0x1C = 0xE) puts it in, and 0x004A7CF0 leaves the
    // camera alone then - THUG2's skater camera animations are the skate module's camera movies (movie_cfuncs.cpp).
    objects::VideoHub* camera_movies = objects::game_hooks().camera_movies();
    if (skater::career_physics::source_cheat_on(skater::career_physics::SourceCheat::kFirstPerson) &&
        (camera_movies == nullptr || !camera_movies->any_movies())) {
        constexpr float kHeadUp = 72.0F;      // (0x0058E9E0)
        constexpr float kHeadForward = 24.0F; // (0x0058EA34)
        const maths::Mat4& drawn =
            (rider_ref_->is_local_skater() != 0U) ? *skater_display_matrix(rider_ref_) : rider_ref_->display_matrix();
        core::at(view.row, 0) = -core::at(drawn.row, 0);
        core::at(view.row, 1) = core::at(drawn.row, 1);
        core::at(view.row, 2) = -core::at(drawn.row, 2);
        maths::Vec4 head = rider_ref_->at_point();
        head += kHeadUp * core::at(drawn.row, 1);
        head += kHeadForward * core::at(drawn.row, 2);
        head.w = 1.0F;
        camera_component->entity()->at_point() = head;
    }
}

// The orientation to look along: the skater's (its display matrix), or on a wall ride and while +0x2EC holds
// it, the last one; a wall ride notes how far the wall's facing turned.
void RiderChaseView::follow_skater(maths::Mat4& orient, ChaseFrame& chase)
{
    const int physics_state = chase.physics_state;
    auto* core = core::down_cast<skater::SkaterPhysicsModule>(rider_ref_->fetch_module(kCorePhysics));
    GameEntity* skater = nullptr; // (rider_ref_, read again where it is used)
    bool& turned = chase.turned;
    if (physics_state != 2 && (!core || (core->point_rail_spin() == 0U))) {
        wall_ride_frames_ = 0;
        skater = rider_ref_;
        orient = (skater->is_local_skater() != 0U) ? seen_matrix(skater) : skater->display_matrix();
        skater_matrix_ = orient;
    } else {
        orient = skater_matrix_;
        if (physics_state == 2) {
            skater = rider_ref_;
            const maths::Vec4& facing = (skater->is_local_skater() != 0U)
                                            ? core::at(skater_display_matrix(skater)->row, 2)
                                            : core::at(skater->display_matrix().row, 2);
            if (wall_ride_frames_ == 0) {
                maths::Vec4& wall = wall_facing_;
                wall = facing;
                wall.y = 0.0F;
                wall.make_unit();
            } else {
                maths::Vec4 flat(facing.x, 0.0F, facing.z, facing.w);
                flat.make_unit();
                const maths::Vec4& wall = wall_facing_;
                maths::X87 was = maths::x87fn::atan2(maths::X87(wall.z), maths::X87(wall.x));
                maths::X87 now = maths::x87fn::atan2(maths::X87(flat.z), maths::X87(flat.x));
                if (was < 0.0) {
                    was += maths::kTwoPi;
                }
                if (now < 0.0) {
                    now += maths::kTwoPi;
                }
                if (maths::x87fn::fabs(now - was) > kTurnedAngle) {
                    turned = true;
                }
            }
            ++wall_ride_frames_;
        }
    }
}

void RiderChaseView::ease_roll(const ChaseFrame& chase)
{
    const int physics_state = chase.physics_state;
    const bool instant = chase.instant;
    // The roll: on a rail on the skater's model, the balance's lean.
    maths::X87 roll = 0.0;
    if (physics_state == 4 && (rider_ref_->is_local_skater() != 0U)) {
        auto* balance = core::down_cast<RiderTeeterMoves>(rider_ref_->fetch_module(kBalanceTrick));
        roll = maths::X87(balance_roll_scale()) * balance->grind().lean();
    }
    float& roll_now = roll_;
    if (roll_now != roll) {
        if (instant) {
            roll_now = static_cast<float>(roll);
        } else {
            roll_now = static_cast<float>(((roll - roll_now) * look_rate_) + roll_now);
        }
    }
}

void RiderChaseView::face_velocity(maths::Mat4& orient, const ChaseFrame& chase)
{
    const int physics_state = chase.physics_state;
    const RiderBoardPhysics* control = control_;
    GameEntity* skater = nullptr; // (rider_ref_, read again where it is used)
    // The facing from the velocity (or straight down).
    skater = rider_ref_;
    const float velocity_z = skater->vel().z;
    const float velocity_x = skater->vel().x;
    const bool look_down = get_look_down();
    if (!(control && control->is_halted())) {
        const maths::X87 horizontal =
            maths::x87fn::sqrt((maths::X87(velocity_x) * velocity_x) + (maths::X87(velocity_z) * velocity_z));
        bool along = false;
        if (horizontal > kSlowHorizontal) {
            along = !look_down;
        } else {
            along = !look_down && (state_ref_->flag(PoseFlag::kAcidDrop).on != 0U);
        }
        const bool skip =
            !(horizontal > kSlowHorizontal) && !look_down && (state_ref_->flag(PoseFlag::kAcidDrop).on == 0U);
        if (!skip) {
            maths::Vec4& right = core::at(orient.row, 0);
            maths::Vec4& up_row = core::at(orient.row, 1);
            maths::Vec4& facing = core::at(orient.row, 2);
            if (along) {
                skater = rider_ref_;
                facing = skater->vel();
                objects::RiderPoseState* pose = state_ref_;
                if (pose->flag(PoseFlag::kAcidDrop).on != 0U) {
                    facing.x = 0.0F;
                    facing.z = 0.0F;
                    facing += pose->drop_velocity();
                }
                facing.make_unit();
                maths::X87 ux = 0.0;
                maths::X87 uy = 0.0;
                maths::X87 uz = 0.0;
                maths::X87 uw = 0.0;
                maths::X87 up_part = 0.0;
                if (physics_state == 1) {
                    ux = 0.0, uy = 1.0, uz = 0.0, uw = 1.0;
                    if ((pose->flag(PoseFlag::kAcidDrop).on != 0U) && facing.y < 0.0F) {
                        up_part = static_cast<float>(
                            (((maths::X87(facing.z) * 0.0) + (maths::X87(facing.x) * 0.0)) +
                             facing.y) *
                            kAirLookDown);
                    } else {
                        up_part = facing.y;
                    }
                    up_row = maths::Vec4(0.0F, 1.0F, 0.0F, 1.0F);
                } else if (physics_state == 2) {
                    ux = 0.0, uy = 1.0, uz = 0.0, uw = 1.0;
                    up_part = facing.y;
                } else {
                    const maths::Vec4& normal = pose->floor_normal();
                    ux = normal.x, uy = normal.y, uz = normal.z, uw = normal.w;
                    up_part =
                        static_cast<float>((((ux * facing.x) + (uy * facing.y)) + (uz * facing.z)) * kGroundLookDown);
                }
                // The facing less its part along that up.
                auto kw = static_cast<float>(uw * up_part);
                auto kz = static_cast<float>(uz * up_part);
                const maths::X87 ky = uy * up_part;
                const maths::X87 kx = ux * up_part;
                facing.x = static_cast<float>(facing.x - kx);
                facing.y = static_cast<float>(facing.y - ky);
                facing.z -= kz;
                facing.w -= kw;
                facing.make_unit();
            } else {
                facing = maths::Vec4(0.0F, -1.0F, 0.0F, 1.0F);
                FreeLookModule* look_around = free_look_module_;
                if (!look_around->locked() && !look_around->turning() && physics_state != 3) {
                    look_around->set_lean_angle(0.0F);
                    free_look_module_->set_heading(0.0F);
                }
            }
            perpendicular(right, up_row, facing);
            right.make_unit();
            perpendicular(up_row, facing, right);
            up_row.make_unit();
        }
    }
}

void RiderChaseView::tilt_and_turn(maths::Mat4& orient, const ChaseFrame& chase)
{
    const int physics_state = chase.physics_state;
    const bool turned = chase.turned;
    GameEntity* skater = nullptr; // (rider_ref_, read again where it is used)
    // The tilt in the air: up to 20 degrees, back to level after.
    float& air_tilt = air_tilt_;
    bool wall_ride = false;
    if (physics_state == 1) {
        const maths::X87 tilt = (maths::X87(frame_clock::get_slomo_frame_seconds()) * kFramesPerSecond * air_tilt_rate()) + air_tilt;
        air_tilt = static_cast<float>(tilt);
        if (tilt > kAirTiltMaxValue) {
            air_tilt = std::bit_cast<float>(kAirTiltMax);
        }
    } else {
        if (air_tilt > 0.0F) {
            const maths::X87 tilt =
                air_tilt - (maths::X87(frame_clock::get_slomo_frame_seconds()) * kFramesPerSecond * tilt_recovery());
            air_tilt = static_cast<float>(tilt);
            if (tilt < 0.0) {
                air_tilt = 0.0F;
            }
        } else if (air_tilt < 0.0F) {
            const maths::X87 tilt =
                (maths::X87(frame_clock::get_slomo_frame_seconds()) * kFramesPerSecond * tilt_recovery()) + air_tilt;
            air_tilt = static_cast<float>(tilt);
            if (tilt > 0.0) {
                air_tilt = 0.0F;
            }
        }
        wall_ride = physics_state == 2;
    }
    maths::Mat4 rotation{};
    FreeLookModule* look_around = free_look_module_;
    bool lip_tilted = false;
    if (!wall_ride) {
        const float heading = look_around->mode_heading() + look_around->heading();
        get_multiply(&orient, &maths::make_yaw_matrix(rotation, heading), &orient);
        if (physics_state == 3) {
            get_multiply(&orient, &maths::make_pitch_matrix(rotation, lip_trick_tilt_ + air_tilt_), &orient);
            lip_tilted = true;
        }
    } else {
        if (look_around) {
            look_around->set_heading(0.0F);
            free_look_module_->assign_locked(false);
        }
        if (wallride_offset_angle_ != 0.0F && turned) {
            skater = rider_ref_;
            const maths::Vec4 world_up(0.0F, 1.0F, 0.0F, 1.0F);
            maths::Vec4 across = maths::cross_vec(core::at(skater->basis_frame().row, 1), world_up);
            across.make_unit();
            const maths::X87 side = ((maths::X87(across.z) * core::at(skater->basis_frame().row, 2).z) +
                                 (maths::X87(across.y) * core::at(skater->basis_frame().row, 2).y)) +
                                (maths::X87(core::at(skater->basis_frame().row, 2).x) * across.x);
            const float sign = side < 0.0 ? 1.0F : -1.0F; // (-1 when facing along it, or not a number)
            orient.yaw_locally(static_cast<float>(maths::X87(sign) * wallride_offset_angle_));
        }
    }
    if (!lip_tilted) {
        const objects::RiderPoseState* pose = state_ref_;
        if (!vert_air(pose)) {
            get_multiply(&orient, &maths::make_pitch_matrix(rotation, lean_angle_ + air_tilt_), &orient);
        }
    }
    if (physics_state != 2 || lip_tilted) {
        const float tilt = free_look_module_->lean_angle();
        get_multiply(&orient, &maths::make_pitch_matrix(rotation, tilt), &orient);
    }
}

void RiderChaseView::look_along_lip(maths::Mat4& orient, const ChaseFrame& chase)
{
    const int physics_state = chase.physics_state;
    // On a lip: looking along it (a quarter turn), or - with something in the way that way - the other way.
    if (physics_state == 3) {
        lip_turn() = kHalfPi;
        int& lip = lip_state_;
        if (lip == 0) {
            orient.rotate_y(kHalfPi);
            render::ProbeRay feeler;
            maths::Vec4 side(core::at(orient.row, 2).x, 0.0F, core::at(orient.row, 2).z, 1.0F);
            side.make_unit();
            const maths::Vec4& position = rider_ref_->at_point();
            const maths::Vec4& facing = core::at(orient.row, 2);
            const maths::X87 back_w = maths::X87(facing.w) * kLipBack;
            const maths::X87 back_z = maths::X87(facing.z) * kLipBack;
            auto back_y = static_cast<float>(facing.y * maths::X87(kLipBack));
            auto back_x = static_cast<float>(facing.x * maths::X87(kLipBack));
            auto start_w = static_cast<float>(position.w - back_w);
            const maths::X87 start_z = position.z - back_z;
            const float origin_coord_y = position.y - back_y;
            const maths::Vec4 start(position.x - back_x, origin_coord_y, static_cast<float>(start_z), start_w);
            const maths::X87 reach_w = maths::X87(side.w) * kLipReach;
            auto reach_z = static_cast<float>(side.z * maths::X87(kLipReach));
            auto reach_y = static_cast<float>(side.y * maths::X87(kLipReach));
            auto reach_x = static_cast<float>(side.x * maths::X87(kLipReach));
            const maths::Vec4 end(start.x - reach_x, start.y - reach_y, static_cast<float>(start_z) - reach_z,
                                  static_cast<float>(start_w - reach_w));
            feeler.set_excluded({.ignore = one_probe() ? render::FaceFlag::kCameraPasses : render::kCameraIgnoredFaceFlags,
                                 .require = render::kNoFaceFlags});
            if (feeler.get_collision_along(&start, &end, true) != 0) {
                const float first_distance = feeler.reach();
                orient.rotate_y(lip_turn() * -kLipTurnFactor);
                maths::Vec4 other(core::at(orient.row, 2).x, 0.0F, core::at(orient.row, 2).z, 1.0F);
                other.make_unit();
                const maths::Vec4 back = rider_ref_->at_point() - core::at(orient.row, 2) * kLipBack;
                const maths::Vec4 other_end = back - other * kLipReach;
                if ((feeler.get_collision_along(&back, &other_end, true) == 0) ||
                    !(feeler.reach() >= first_distance || std::isnan(feeler.reach()))) {
                    lip = 2;
                } else {
                    orient.rotate_y(lip_turn() * kLipTurnFactor);
                    lip = 1;
                }
            } else {
                lip = 1;
            }
        } else if (lip == 1) {
            orient.rotate_y(kHalfPi);
        } else {
            orient.rotate_y(-kHalfPi);
        }
    } else {
        lip_state_ = 0;
    }
    // Blocked on a lip: the skater's script flag (bit 0x16B8E4CB) set, else cleared.
    {
        auto* pose = rider_ref_;
        if (pose && lip_state_ == 2) {
            pose->flag_bits() |=
                1U << (script::fetch_int_value(kHideFlagBit) & kShiftCountMask); // (SHL: the count's low 5 bits)
        } else {
            rider_ref_->flag_bits() &= ~(1U << (script::fetch_int_value(kHideFlagBit) & kShiftCountMask));
        }
    }
}

void RiderChaseView::slerp_view(maths::Mat4& view, const maths::Mat4& orient, const ChaseFrame& chase)
{
    // The view looking along the orientation (right and at reversed), slerped from the camera's.
    const bool instant = chase.instant;
    const float seconds = chase.seconds;
    const float last_facing_z = chase.last_facing_z_;
    const float last_facing_y = chase.last_facing_y_;
    const float last_facing_x = chase.last_facing_x_;
    maths::Mat4 goal{};
    goal.set_from_euler_angles(0.0F, 0.0F, 0.0F);
    core::at(goal.row, 0) =
        maths::Vec4(-core::at(orient.row, 0).x, -core::at(orient.row, 0).y, -core::at(orient.row, 0).z, 0.0F);
    core::at(goal.row, 1) =
        maths::Vec4(core::at(orient.row, 1).x, core::at(orient.row, 1).y, core::at(orient.row, 1).z, 0.0F);
    core::at(goal.row, 2) =
        maths::Vec4(-core::at(orient.row, 2).x, -core::at(orient.row, 2).y, -core::at(orient.row, 2).z, 0.0F);
    core::at(goal.row, 3) = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
    core::at(view.row, 3) = maths::Vec4(0.0F, 0.0F, 0.0F, 1.0F);
    if (instant) {
        view = goal;
    }
    auto* slerp = arc_blender_;
    const bool aligned = ((maths::X87(core::at(goal.row, 0).x) * core::at(view.row, 0).x) +
                          (maths::X87(core::at(goal.row, 0).y) * core::at(view.row, 0).y) +
                          (maths::X87(core::at(goal.row, 0).z) * core::at(view.row, 0).z)) > kAligned &&
                         dot_zyx(core::at(goal.row, 1), core::at(view.row, 1)) > kAligned &&
                         dot_zyx(core::at(goal.row, 2), core::at(view.row, 2)) > kAligned;
    if (!aligned) {
        slerp->set_matrices(view, goal);
        const maths::Mat4 from = view;
        view = goal;
        if (vert_air(state_ref_)) {
            slerp->fetch_mat(view, static_cast<float>(skater::career_physics::camera_blend(vert_air_slerp_, seconds)));
            settle_time_ = 1.0F / kSettleDivisor;
        } else if (state_ref_->cur_phase() == 0 && settle_time_ >= seconds) {
            settle_time_ = static_cast<float>(settle_time_ - maths::X87(seconds));
            slerp->fetch_mat(view, static_cast<float>(skater::career_physics::camera_blend(vert_air_landed_slerp_, seconds)));
        } else {
            settle_time_ = 0.0F;
            slerp->fetch_mat(view, static_cast<float>(skater::career_physics::camera_blend(slerp_, seconds)));
            // How far the facing turned this frame: a sharper turn than the last slows the slerp from the last view.
            const maths::X87 turn = ((maths::X87(last_facing_z) * core::at(view.row, 2).z) +
                                 (maths::X87(last_facing_x) * core::at(view.row, 2).x)) +
                                (maths::X87(last_facing_y) * core::at(view.row, 2).y);
            const maths::X87 limit = maths::X87(turn_cosine_) * kCosineDecay;
            if (turn >= limit || turn != turn) {
                turn_cosine_ = static_cast<float>(turn);
            } else {
                auto rate = static_cast<float>(turn / limit * slerp_);
                slerp->set_matrices(from, goal);
                slerp->fetch_mat(view, static_cast<float>(skater::career_physics::camera_blend(rate, seconds)));
                turn_cosine_ = static_cast<float>(turn_cosine_ * maths::X87(kCosineDecay));
            }
        }
    }
}

void RiderChaseView::place_view(maths::Mat4& view, const ChaseFrame& chase, ObjectModule* camera_component)
{
    const int physics_state = chase.physics_state;
    const bool instant = chase.instant;
    const maths::Vec4 up = chase.up;
    // Where: the target, behind along the view and above along the up; looking at it from above the skater.
    maths::Vec4 target{};
    fetch_goal(&target, instant);
    float height = 0.0F;
    float distance = 0.0F;
    if (instant) {
        const float rate = zoom_ease_rate_;
        zoom_ease_rate_ = 1.0F;
        const ZoomOffsets offsets = get_zoomed_offsets();
        height = offsets.height;
        distance = offsets.distance;
        zoom_ease_rate_ = rate;
    } else {
        const ZoomOffsets offsets = get_zoomed_offsets();
        height = offsets.height;
        distance = offsets.distance;
    }
    {
        const maths::Vec4& at = core::at(view.row, 2);
        const maths::X87 bx = maths::X87(distance) * at.x;
        const maths::X87 by = maths::X87(distance) * at.y;
        auto bz = static_cast<float>(maths::X87(distance) * at.z);
        auto bw = static_cast<float>(maths::X87(distance) * at.w);
        target.x = static_cast<float>(target.x + bx);
        target.y = static_cast<float>(target.y + by);
        target.z += bz;
        target.w += bw;
    }
    maths::Vec4 lift{};
    {
        const maths::X87 ux = maths::X87(up.x) * height;
        const maths::X87 uy = maths::X87(height) * up.y;
        const maths::X87 uz = maths::X87(height) * up.z;
        auto uw = static_cast<float>(maths::X87(height) * up.w);
        lift = maths::Vec4(static_cast<float>(ux), static_cast<float>(uy), static_cast<float>(uz), uw);
        target.x += lift.x;
        target.y = static_cast<float>(target.y + uy);
        target.z = static_cast<float>(target.z + uz);
        target.w += uw;
    }
    const maths::Vec4& position = rider_ref_->at_point();
    const maths::X87 eye_y = maths::X87(lift.y) + position.y;
    const maths::X87 eye_z = maths::X87(lift.z) + position.z;
    const maths::Vec4 eye(lift.x + position.x, static_cast<float>(eye_y), static_cast<float>(eye_z),
                          lift.w + position.w);
    maths::Vec4 look{};
    look.w = 1.0F;
    look.x = eye.x - target.x;
    look.y = static_cast<float>(eye_y - target.y);
    look.z = static_cast<float>(eye_z - target.z);
    look.make_unit();
    maths::Vec4 look_up = core::at(view.row, 1);
    maths::Vec4 look_right{};
    perpendicular(look_right, look_up, look);
    look_right.make_unit();
    perpendicular(look_up, look, look_right);
    look_up.make_unit();
    if (roll_ != 0.0F) {
        look_up.rotate_about_axis(look, roll_);
        look_right.rotate_about_axis(look, roll_);
    }
    core::at(view.row, 0) = maths::Vec4(-look_right.x, -look_right.y, -look_right.z, 0.0F);
    core::at(view.row, 1) = maths::Vec4(look_up.x, look_up.y, look_up.z, 0.0F);
    core::at(view.row, 2) = maths::Vec4(-look.x, -look.y, -look.z, 0.0F);
    if (shake_left_ > 0.0F) {
        apply_shake(&target, &view);
    }

    // Kept clear of the world (unless riding something on a lip).
    bool avoid = true;
    if (rider_ref_->is_local_skater() != 0U) {
        auto* physics = core::down_cast<skater::SkaterPhysicsModule>(rider_ref_->fetch_module(kCorePhysics));
        if (physics->ride()->ride() && physics_state == 3) {
            avoid = false;
        }
    }
    if (avoid) {
        const maths::Vec4& at = core::at(view.row, 2);
        auto bx = static_cast<float>(maths::X87(distance) * at.x);
        const maths::X87 by = maths::X87(distance) * at.y;
        const maths::X87 bz = maths::X87(distance) * at.z;
        auto bw = static_cast<float>(maths::X87(distance) * at.w);
        const maths::Vec4 focus(target.x - bx, static_cast<float>(target.y - by), static_cast<float>(target.z - bz),
                                target.w - bw);
        if (one_probe()) {
            pull_in_by_one_probe(target, focus, distance);
        } else {
            avoid_camera_collisions(&target, &view, &focus, &eye, true, true);
        }
    }
    target.w = 1.0F;
    camera_component->entity()->at_point() = target;
    // (not original: the point looked at - above the skater - is the rain's and the snow's focus, engine/gfx/rt_scene.h)
    render::rt::note_focus_point({eye.x, eye.y, eye.z}, {target.x, target.y, target.z});
    if (instant) {
        core::down_cast<ViewpointModule>(camera_component)->view_camera()->remember_prev_pos();
    }
}

} // namespace objects
