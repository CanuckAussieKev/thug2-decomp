// The skater core physics component: the gravity, a vert target to land on, the speed override, wall push-offs,
// turning round when going backwards, flip spins and stepping up (0x004FEE10-0x00500012).
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include <cmath>
#include <cstdint>
#include "game/rider/career_physics.h"
#include "game/rider/jump_log.h"
#include <initializer_list>
#include <array>

#include "base/core/checksums.h"
#include "base/core/enum_ops.h"
#include "base/core/dbg.h"
#include "base/maths/shape_tests.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/render/coll_cache.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/control_pad.h"
#include "engine/objects/model_component.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/skate/career.h"
#include "game/rider/core_physics.h"
#include "game/rider/drop_frame.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/rider.h"
#include "game/rider/trick_component.h"
#include "engine/gfx/model_utils.h"
#include "game/skate/skate_module.h"
#include "game/online/gamenet_manager.h"
#include "game/rider/balance_trick.h"
#include "game/rider/skater_state.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "game/online/net_game_state.h"
#include "game/skate/career_moves.h"
#include "game/rider/flip_and_rotate.h"
#include "engine/render/coll_obj.h"
#include <bit>

namespace skater {

using namespace physics;

namespace {
constexpr int kCounterWrap = 10;
constexpr float kReflectFactor = 2.0F; // a velocity bounced off a wall: minus twice its normal part
constexpr int kHalfTurnDegrees = 180;
constexpr uint32_t kCircle = 0x2B489A86U; // Circle
constexpr uint32_t kSquare = 0x321C9756U; // Square
int& grind_counter()
{
    static int grind_counter{};
    return grind_counter;
}

// Physics values, stats, script values and scripts (names not recovered).
constexpr uint32_t kOverrideStat = 0x2EACDDB3;
constexpr uint32_t kOverrideMaxFactor = 0xC6B38BE0;
constexpr uint32_t kOverrideRunDown = 0xF9B006AA;
constexpr uint32_t kGravity = 0xFAA40754;
constexpr uint32_t kGravityScale = 0xC31CA696;
constexpr uint32_t kGravityScaleVert = 0x441C38A0;
constexpr uint32_t kMoonCheat = 0x9C8C6DF1;
constexpr uint32_t kMoonGravity = 0x0EC128F0;
constexpr uint32_t kFallScale = 0xBE33A41E;
constexpr uint32_t kPushOffWait = 0x0017D543;
constexpr uint32_t kPushOffAngle = 0x1483FD01;
constexpr uint32_t kPushOffEvent = 0x4C03635B;
constexpr uint32_t kPushOffSlowing = 0x1112FB1C;
constexpr uint32_t kPushOffSpeed = 0xB78542C2;
constexpr uint32_t kBackwardsSpeed = 0x2BF71EEB;
constexpr uint32_t kTurnRoundScript = 0x3A8D6AB2;
constexpr uint32_t kNoTurnRoundScript = 0xB1C84B5A;
constexpr uint32_t kBackwardsScript = 0xA496AEBD;
constexpr uint32_t kSkaterFlipAndRotate = 0x488AF07A; // SkaterFlipAndRotate (a component)
constexpr uint32_t kJumpReleaseEvent = 0x8FFEFB28;
constexpr uint32_t kFlipSpins = 0xB75D73E5; // AerialFlips (the flips and rolls: Up Up, Down Down, Left Left, Right Right)
constexpr uint32_t kSpinButton1 = 0x24715AF5;
constexpr uint32_t kSpinButton2 = 0xBD780B4F;
constexpr uint32_t kSpinX = 0x0AFFD09D;
constexpr uint32_t kSpinY = 0x7DF8E00B;
constexpr uint32_t kSpinZ = 0xE4F1B1B1;
constexpr uint32_t kSpinScript = 0xD8FA65D7; // display_flip_text
constexpr uint32_t kStepUpHeight = 0x786B3272;
constexpr uint32_t kTrickModuleKey = 0x270F56E1;  // Trick
constexpr uint32_t kModelModuleName = 0x286A8D26; // Model

// The balance tricks and boards for which going backwards isn't turned round (their checksums).
constexpr uint32_t kBalanceTrickA = 0xEF24413B;
constexpr uint32_t kBalanceTrickB = 0x0AC90769;
constexpr auto kBoards = std::to_array<uint32_t>({0xEF24413B, 0x89B7DBE4, 0xA84EF276, 0x2FD8E618, 0xEFF59585, 0xC692E824});

// The game's constants.
constexpr float kTargetFirst = 10.0F;            // 0x00646710
constexpr float kTargetLast = 500.0F;            // 0x0064BC80
constexpr float kTargetStep = 6.0F;              // 0x00646284
constexpr float kTargetDrop = 4000.0F;           // 0x0064B8F8
constexpr float kTargetLift = 400.0F;            // 0x00646288
constexpr float kTargetVertY = 0.707F;           // 0x006467BC
constexpr float kDestHeading = 0.95F;            // 0x0064BC7C
constexpr float kTargetOpposite = -0.866F;       // 0x00646960
constexpr float kOverrideStart = 1.25F;          // 0x00649AC4
constexpr float kAirBoostFactor = 1.1F;          // 0x0064A300
constexpr uint32_t kNoLimit = 0x60AD78EC;        // (float bits: about 1e20)
constexpr float kBarelyMoving = 0.00001F;        // 0x006453B8
constexpr float kDegrees = 0.01745329238474369F; // 0x00645464 (pi / 180)
constexpr float kPushOffStill = 0.001F;          // 0x006461D8
constexpr float kStepUpGround = 0.5F;            // 0x006453BC
constexpr float kStepUpLift = 0.1F;              // 0x00645D74
constexpr float kFlipSpinTime = 50.0F;

// The state component's flags.

// The pad's buttons (offsets into the input component).

maths::X87 get_seconds(uint32_t milliseconds) { return maths::X87(milliseconds); }
objects::GameEntity* get_composite(objects::GameEntity* object) { return object; }

// 0x00487AD0 (cdecl): the least of three.
float least_of(float first, float second, float third) { return gfx::least_of(first, second, third); }

} // namespace

// 0x004FEE10
bool SkaterPhysicsModule::find_vert_target(const maths::Vec4* direction, const maths::Vec4* facing, bool* not_opposite,
                                           VertTarget* target, bool* object_alive, TransferKinds kinds)
{
    render::ProbeRay feeler;
    render::HitMeshCache cache;
    maths::BBox box;
    // The box: from 10 out to 500 out, 4000 down.
    for (const float out : {kTargetFirst, kTargetLast}) {
        const maths::Vec4& position = entity()->at_point();
        const maths::X87 w = maths::X87(direction->w) * out;
        auto z = static_cast<float>(direction->z * maths::X87(out));
        auto y = static_cast<float>(direction->y * maths::X87(out));
        auto x = static_cast<float>(direction->x * maths::X87(out));
        maths::Vec4 corner(x + position.x, y + position.y, z + position.z, static_cast<float>(w + position.w));
        box.append_spot(corner);
        corner.y = static_cast<float>(corner.y - maths::X87(kTargetDrop));
        box.append_spot(corner);
    }
    cache.tick_frame(box);
    feeler.set_hit_cache(&cache);

    float distance = kTargetFirst;
    maths::X87 along = 0.0;
    bool found = false;
    for (;;) {
        const maths::Vec4& position = entity()->at_point();
        const maths::X87 w = maths::X87(distance) * direction->w;
        auto z = static_cast<float>(maths::X87(distance) * direction->z);
        auto y = static_cast<float>(maths::X87(distance) * direction->y);
        auto x = static_cast<float>(maths::X87(distance) * direction->x);
        const float at_y = y + position.y;
        const maths::Vec4 at(x + position.x, at_y, z + position.z, static_cast<float>(w + position.w));
        feeler.line().start = at;
        feeler.line().end = at;
        feeler.line().end.y = static_cast<float>(at_y - maths::X87(kTargetDrop));
        // (NOT ORIGINAL, round T1DIFFS2: from the point's own height in a career whose game started it there -
        // kVertTargetFeelerFromPoint, THUG.exe 0x0055DF90)
        if (!skater::career_physics::differs(skater::career_physics::EngineDifference::kVertTargetFeelerFromPoint)) {
            feeler.line().start.y = static_cast<float>(at_y + maths::X87(kTargetLift));
        }
        if ((feeler.get_hit_shape(true, false) != 0) &&
            (core::any(feeler.hit().face_flags_ & render::FaceFlag::kVert)) &&
            !(maths::x87fn::fabs(maths::X87(feeler.surface_dir().y)) >= kTargetVertY ||
              std::isnan(feeler.surface_dir().y))) {
            maths::Vec4 flat(feeler.surface_dir().x, 0.0F, feeler.surface_dir().z, feeler.surface_dir().w);
            flat.make_unit();
            along = ((maths::X87(flat.z) * facing->z) + (maths::X87(flat.y) * facing->y)) +
                    (maths::X87(flat.x) * facing->x);
            // (NOT ORIGINAL, round PHYS4: a career that refuses one kind of transfer passes its targets over - the
            // header's TransferKinds; THUG2's modes take any.)
            const bool hip = static_cast<float>(along) > kTargetOpposite;
            if (along <= kDestHeading && (kinds == TransferKinds::kAny || hip == (kinds == TransferKinds::kHips))) {
                found = true;
                break;
            }
        }
        const maths::X87 next = maths::X87(distance) + kTargetStep;
        distance = static_cast<float>(next);
        if (!(next < kTargetLast)) {
            break;
        }
    }
    if (!found) {
        return false;
    }
    target->point = feeler.contact_pos();
    target->normal = feeler.surface_dir();
    *object_alive = feeler.hit_object_alive();
    drop_frame::note_target(this, *object_alive ? feeler.get_hit_object() : nullptr); // (not original: drop_frame.h)
    *not_opposite = static_cast<float>(along) > kTargetOpposite;
    return true;
}

// 0x004FF200
void SkaterPhysicsModule::update_speed_override()
{
    objects::GameEntity* object = object_of(this);
    float& factor = speed_override_;
    if ((frame_flags_.began_in_drop != 0U) && (state_->flag(PoseFlag::kAcidDrop).on == 0U) &&
        (state_->flag(PoseFlag::kBailing).on == 0U)) {
        auto stat = static_cast<float>(stat_value(object, kOverrideStat));
        const maths::X87 speed = length_unrounded(entity()->vel());
        auto speed_rounded = static_cast<float>(speed);
        if (speed < maths::X87(stat) * kOverrideStart) {
            return;
        }
        const float most = tuning_float_lookup(kOverrideMaxFactor, object);
        const maths::X87 over = maths::X87(speed_rounded) / stat;
        factor = over < most ? static_cast<float>(over) : most;
        limits_.max = std::bit_cast<float>(kNoLimit);
        limits_.max_max = std::bit_cast<float>(kNoLimit);
    } else if (speed_override_ == 1.0F) { // (1: off)
        return;
    }
    limits_.time = -1.0F;
    const maths::X87 left = factor - (maths::X87(tuning_float_lookup(kOverrideRunDown, object)) * frame_.length);
    factor = static_cast<float>(left);
    if (left >= 1.0 || left != left) {
        auto stat = static_cast<float>(stat_value(object_of(this), kOverrideStat));
        auto max = static_cast<float>(maths::X87(stat) * factor);
        object = object_of(this);
        float limit = 0.0F;
        if (state_->cur_phase() != 1) {
            auto speed = static_cast<float>(length_unrounded(object->vel()) * kAirBoostFactor);
            limit = least_of(max, speed, limits_.max);
        } else {
            const float current = limits_.max;
            limit = max < current ? max : current;
        }
        if (limit >= stat || limit != limit) {
            limits_.max = limit;
            auto inverse = static_cast<float>(1.0 / stat);
            auto share = static_cast<float>(stat_value(object, kOverrideStat) * inverse * limits_.max);
            int& counter = grind_counter();
            counter = (counter + 1) % kCounterWrap;
            limits_.max_max = share;
            // (Every tenth time: a line printed, compiled out - an inlined loop that runs once.)
            while (counter == 0) {
                debug::printf("Post-Transfer Speed Limit Overrides:  current / standard = %.2f\n",
                              static_cast<double>(inverse) * limits_.max);
                counter = (counter + 1) % kCounterWrap;
            }
            return;
        }
    }
    factor = 1.0F;
    if (limits_.time == -kTimerForLevel) { // (never: it was just set to -1)
        return;
    }
    limits_.time = 0.0F;
}

// 0x004FF470
maths::X87 SkaterPhysicsModule::get_gravity()
{
    objects::GameEntity* object = object_of(this);
    objects::RiderPoseState* flags = state_;
    const float gravity = tuning_float_lookup(kGravity, object);
    const bool vert = (flags->flag(PoseFlag::kVertAir).on != 0U) || (flags->flag(PoseFlag::kAcidDrop).on != 0U);
    // (not original, round CAREERPHYSICS: in a ported career with its game's physics the hang value is THPS3's /
    // THPS4's stat range, scaled by the hangtime stat - THPS3.exe 0x004A25A0 via 0x0049F670, THPS4.exe 0x004C07E0 via
    // 0x004BC790; THUG2's is a plain number: game/rider/career_physics.h)
    auto result = static_cast<float>(
        gravity / maths::X87(static_cast<float>(
                      skater::career_physics::scaled(object, vert ? kGravityScaleVert : kGravityScale))));
    auto* career = modules::Skate::sole()->career().get();
    if (career->is_code_on(kMoonCheat)) {
        career->set_global_flag(script::fetch_int_value(kMoonCheat));
        result = static_cast<float>(maths::X87(tuning_float_lookup(kMoonGravity, object)) * result);
        online::net_game_state().set_cheat_flag(true);
    }
    const float scale = script::fetch_float(kFallScale);
    if (scale != 0.0F && !(entity()->vel().y > 0.0F) && entity()->vel().y == entity()->vel().y) {
        return maths::X87(scale) * result;
    }
    return result;
}

// 0x004FF590
void SkaterPhysicsModule::get_along_facing(maths::Vec4* velocity)
{
    const maths::X87 length = length_unrounded(*velocity);
    if (!(length > kBarelyMoving)) {
        return;
    }
    // NOT ORIGINAL (round T3CHEATS2): THPS3's snowboard cheat (career_physics.h SourceCheat - 0x0049E5E0): the velocity
    // drawn toward its part along the facing by 1 - SnowBoard_Friction a frame, not put along it - the board slides
    if (skater::career_physics::source_cheat_on(skater::career_physics::SourceCheat::kSnowboard)) {
        static const uint32_t kSnowboardFriction = checksums::hash_from_text("SnowBoard_Friction");
        const maths::Vec4& facing = core::at(entity()->basis_frame().row, 2);
        const float along = maths::dot_vec(*velocity, facing);
        const maths::Vec4 projected = along * facing;
        const maths::X87 keep = 1.0 - static_cast<double>(skater::career_physics::fetch_float(kSnowboardFriction));
        velocity->x = static_cast<float>((maths::X87(velocity->x) - projected.x) * keep + projected.x);
        velocity->y = static_cast<float>((maths::X87(velocity->y) - projected.y) * keep + projected.y);
        velocity->z = static_cast<float>((maths::X87(velocity->z) - projected.z) * keep + projected.z);
        return;
    }
    const maths::X87 inverse = 1.0 / length;
    velocity->x = static_cast<float>(inverse * velocity->x);
    velocity->y = static_cast<float>(inverse * velocity->y);
    velocity->z = static_cast<float>(inverse * velocity->z);
    velocity->w = static_cast<float>(inverse * velocity->w);
    const maths::Vec4& facing = core::at(entity()->basis_frame().row, 2);
    const maths::X87 along =
        ((maths::X87(facing.y) * velocity->y) + (maths::X87(facing.z) * velocity->z)) +
        (maths::X87(facing.x) * velocity->x);
    const maths::X87 scale = (along < 0.0 ? -1.0 : 1.0) * length;
    *velocity = facing;
    velocity->x = static_cast<float>(scale * velocity->x);
    velocity->y = static_cast<float>(scale * velocity->y);
    velocity->z = static_cast<float>(scale * velocity->z);
    velocity->w = static_cast<float>(scale * velocity->w);
}

// 0x004FF670
bool SkaterPhysicsModule::wall_push_off()
{
    // NOT ORIGINAL (round CAREERMOVES): no wall push in a ported career whose game had none (career_moves.h)
    if (!ported_career::move_allowed(ported_career::Move::kWallpush)) {
        return false;
    }
    if (input_->pad_primary().button_wedge().held_down() == 0U) {
        return false;
    }
    auto since_last = static_cast<float>(get_seconds(get_since(wallplant_.last_push_off)));
    if (skater::career_physics::fetch_float(kPushOffWait) > since_last) {
        return false;
    }
    const maths::X87 angle = maths::x87fn::sin((skater::career_physics::fetch_float(kPushOffAngle) - 1.0) * kDegrees);
    const maths::Vec4& facing = core::at(entity()->basis_frame().row, 2);
    const maths::Vec4& wall = feelers_.feeler.surface_dir();
    const maths::X87 into = ((maths::X87(facing.z) * wall.z) + (maths::X87(facing.y) * wall.y)) +
                        (maths::X87(facing.x) * wall.x);
    if (-angle <= into) {
        return false;
    }
    auto since_start = static_cast<float>(get_seconds(get_since(wallplant_.time)));
    if (skater::career_physics::fetch_float(kPushOffWait) > since_start) {
        return false;
    }
    static_cast<objects::Entity*>(object_of(this))->post_own_event(kPushOffEvent, nullptr);
    if (state_->flag(PoseFlag::kCancelWallpush).on != 0U) {
        set_timed_flag(this, PoseFlag::kCancelWallpush, 0);
        return false;
    }
    maths::Vec4& velocity = entity()->vel();
    const float bounce = maths::dot_vec(velocity, wall);
    velocity -= kReflectFactor * (bounce * wall);
    const maths::X87 speed_unrounded = length_unrounded(entity()->vel());
    auto speed = static_cast<float>(speed_unrounded);
    maths::Vec4& v = entity()->vel();
    if (speed_unrounded > kPushOffStill) {
        auto slower = static_cast<float>(speed - maths::X87(skater::career_physics::fetch_float(kPushOffSlowing)));
        const float least = skater::career_physics::fetch_float(kPushOffSpeed);
        v *= static_cast<float>(objects::larger_of(least, slower) / maths::X87(speed));
    } else {
        v = -skater::career_physics::fetch_float(kPushOffSpeed) * core::at(entity()->basis_frame().row, 2);
    }
    entity()->vel().align_to_plane(ground_.floor_normal);
    objects::GameEntity* object = object_of(this);
    core::at(object->basis_frame().row, 2) = object->vel();
    core::at(entity()->basis_frame().row, 2).make_unit();
    core::at(entity()->basis_frame().row, 1) = ground_.floor_normal;
    object = object_of(this);
    core::at(object->basis_frame().row, 0) = maths::cross_vec(core::at(object->basis_frame().row, 1), core::at(object->basis_frame().row, 2));
    ground_.display_matrix = entity()->basis_frame();
    wallplant_.last_push_off = get_now();
    return true;
}

// 0x004FF920
void SkaterPhysicsModule::turn_round_if_backwards()
{
    objects::RiderPoseState* flags = state_;
    objects::GameEntity* object = object_of(this);
    if ((flags->flag(PoseFlag::kBailing).on != 0U) || (flags->flag(PoseFlag::kSkitching).on != 0U) ||
        (friction_.braking != 0U)) {
        return;
    }
    const maths::Vec4& v = object->vel();
    const maths::Vec4& forward = core::at(object->basis_frame().row, 2);
    const maths::X87 along = ((maths::X87(v.z) * forward.z) + (maths::X87(v.y) * forward.y)) +
                         (maths::X87(v.x) * forward.x);
    if (!(along < 0.0)) {
        return;
    }
    // (NOT ORIGINAL, round T3CHEATS2: THPS3's snowboard cheat turned round only above 500 - 0x0049D740)
    const maths::X87 least = skater::career_physics::source_cheat_on(skater::career_physics::SourceCheat::kSnowboard)
                                 ? maths::X87(skater::career_physics::kSnowboardFlipSpeed)
                                 : maths::X87(tuning_float_lookup(kBackwardsSpeed, object));
    if (!(least * least < length_sqr_unrounded(v))) {
        return;
    }
    // NOT ORIGINAL (round PHYS3): a ported career whose game turned round without THUG2's scripts (career_moves.h
    // turnaround - THPS3.exe 0x0049D740, THPS4.exe 0x004BA3F0): the matrices turned round and the skater's flip toggled
    // at once (their 0x0049D6D0 / the +0x33FC toggle - RiderSpinAndFlip::get_flip), in a manual too; no
    // flip_skating_backwards, no manual_turnaround.
    const bool scripted = ported_career::move_allowed(ported_career::Move::kTurnaround);
    bool special = scripted && on_vehicle_ != 0U;
    if (scripted && !special) {
        const uint32_t trick = balance_->trick();
        special = trick == kBalanceTrickA || trick == kBalanceTrickB;
    }
    if (special) {
        const uint32_t board = checksums::hash_from_text(trick_->trick_name().data());
        bool plain = false;
        for (const uint32_t listed_board : kBoards) {
            plain = plain || board == listed_board;
        }
        if (!plain) {
            if (manual_turnaround_ != 0U) {
                return;
            }
            manual_turnaround_ = 1;
            script::launch_script(kBackwardsScript, nullptr, static_cast<objects::Entity*>(object_of(this)), false,
                                  nullptr);
            return;
        }
    }
    maths::Vec4& facing = core::at(entity()->basis_frame().row, 2);
    facing = -facing;
    maths::Vec4& right = core::at(entity()->basis_frame().row, 0);
    right = -right;
    maths::Vec4& display_facing = core::at(ground_.display_matrix.row, 2);
    display_facing = -display_facing;
    maths::Vec4& display_right = core::at(ground_.display_matrix.row, 0);
    display_right = -display_right;
    if (!scripted) {
        // (round T1DIFFS2: the flip left as it was in a career whose game only turned the matrices -
        // kTurnRoundKeepsFlip, THUG.exe 0x0055EE80)
        if (skater::career_physics::differs(skater::career_physics::EngineDifference::kTurnRoundKeepsFlip)) {
            jump_log::turned_round(this, "the career's matrices only"); // (not original: [debug] jump_log)
            return;
        }
        core::down_cast<objects::RiderSpinAndFlip>(object_of(this)->fetch_module(kSkaterFlipAndRotate))->get_flip();
        jump_log::turned_round(this, "the career's scriptless flip"); // (not original: [debug] jump_log)
        return;
    }
    if (script::fetch_int_value(kNoTurnRoundScript) == 0) {
        script::launch_script(kTurnRoundScript, nullptr, static_cast<objects::Entity*>(object_of(this)), false,
                              nullptr);
    }
    jump_log::turned_round(this, "THUG2's flip_skating_backwards"); // (not original: [debug] jump_log)
}

// 0x004FFB10
bool SkaterPhysicsModule::jump_released()
{
    objects::RiderPoseState* flags = state_;
    objects::ControlButton* button = &input_->pad_primary().pos_x();
    if ((flags->flag(PoseFlag::kCrouched).on == 0U) || (button->held_down() != 0U)) {
        jump_log::release_check(this, flags->flag(PoseFlag::kCrouched).on != 0U, button->held_down() != 0U, false); // (not original)
        return false;
    }
    jump_charge_ms_ = static_cast<int>(get_since(static_cast<uint32_t>(flags->flag(PoseFlag::kCrouched).changed_at)));
    set_timed_flag(this, PoseFlag::kCrouched, 0);
    button->forget_let_go();
    jump_log::release_check(this, true, false, true); // (not original: [debug] jump_log)
    static_cast<objects::Entity*>(object_of(this))->post_own_event(kJumpReleaseEvent, nullptr);
    return true;
}

// 0x004FFB90
void SkaterPhysicsModule::check_flip_spin()
{
    if (state_->flag(PoseFlag::kBailing).on != 0U) {
        return;
    }
    const objects::PadInputModule* input = input_;
    if (model_rotating_ != 0U) {
        return;
    }
    if ((input->pad_primary().button_round().held_down() == 0U) &&
        (input->pad_primary().button_box().held_down() == 0U)) {
        return;
    }
    model_rotation_.flipped = 0;
    auto* trick = core::down_cast<objects::MoveExecutor>(get_composite(object_of(this))->fetch_module(kTrickModuleKey));
    script::Array* spins = script::fetch_list(kFlipSpins);
    const int count = static_cast<int>(spins->extent());
    script::Struct* spin = nullptr;
    bool found = false;
    for (int i = 0; i < count; ++i) {
        spin = spins->struct_at(static_cast<uint32_t>(i));
        std::array<uint32_t, 3> sequence{}; // (an entry without the two buttons leaves them unset, as the original does)
        spin->read_hash_value(kSpinButton1, &core::at(sequence, 0), 0);
        spin->read_hash_value(kSpinButton2, &core::at(sequence, 1), 0);
        core::at(sequence, 2) = (input->pad_primary().button_round().held_down() != 0U) ? kCircle : kSquare;
        if (trick->check_spin_sequence(sequence, model_rotation_.flip_spin_started != 0)) {
            found = true;
            break;
        }
    }
    if (!found) {
        return;
    }
    model_rotating_ = 1;
    model_rotation_.frames_left = kFlipSpinTime;
    no_rail_tricks_ = 1;
    model_rotation_.flip_spin_started = 1;
    auto* model =
        core::down_cast<objects::MeshInstanceModule>(get_composite(object_of(this))->fetch_module(kModelModuleName));
    int x = 0;
    int y = 0;
    int z = 0;
    if (spin->fetch_int_value(kSpinX, &x, 0) && (x != 0)) {
        model->rotate_display(model_rotation_.frames_left, 0.0F, static_cast<float>(x), 0, true, true, false, false);
    }
    if (spin->fetch_int_value(kSpinY, &y, 0) && (y != 0)) {
        if (y == kHalfTurnDegrees || y == -kHalfTurnDegrees) {
            model_rotation_.flipped = 1;
        }
        model->rotate_display(model_rotation_.frames_left, 0.0F, static_cast<float>(y), 0, true, false, true, false);
    }
    if (spin->fetch_int_value(kSpinZ, &z, 0) && (z != 0)) {
        model->rotate_display(model_rotation_.frames_left, 0.0F, static_cast<float>(z), 0, true, false, false, true);
    }
    script::launch_script(kSpinScript, spin, static_cast<objects::Entity*>(object_of(this)), false, nullptr);
}

// 0x004FFDB0
bool SkaterPhysicsModule::step_up(const maths::Vec4* point)
{
    if (state_->flag(PoseFlag::kBailing).on != 0U) {
        return false;
    }
    render::ProbeRay feeler;
    const float height = tuning_float_lookup(kStepUpHeight, object_of(this));
    const objects::GameEntity* object = object_of(this);
    const maths::Vec4& position = object->at_point();
    // Down from above the higher of the skater and the point to the lower.
    feeler.line().start = position;
    feeler.line().start.y = static_cast<float>(maths::X87(position.y) + height);
    feeler.line().end = position;
    if (point->y < position.y) {
        feeler.line().end.y = point->y;
    }
    // NOT ORIGINAL (round PHYSDIFF): a career whose game stepped up only while rising (career_physics.h
    // kAirStepUpWhenRising): the feeler from the skater's height only, then the rise checked.
    const bool rising_only =
        skater::career_physics::differs(skater::career_physics::EngineDifference::kAirStepUpWhenRising);
    const maths::X87 above = maths::X87(height) + point->y;
    if (above > feeler.line().start.y && !rising_only) {
        feeler.line().start.y = static_cast<float>(above);
    }
    if (feeler.get_hit_shape(true, false) == 0) {
        return false;
    }
    if (rising_only && !(position.y - point->y > kStepUpLift)) {
        // (round PHYS7) Not rising: THPS3.exe 0x004A0640 returns at 0x004A076D without putting back the landing
        // feeler it had saved (the skater's own, +0x867C, which this down feeler used): the landing (0x004A25A0) then
        // takes this hit - at the skater's x, z on the ground, the whole frame's move kept.
        feelers_.feeler.get_assign(feeler);
        return false;
    }
    if (!(feeler.surface_dir().y > kStepUpGround)) {
        return false;
    }
    if (rising_only) {
        // Across from above the point to above the skater: nothing in the way - onto the hit point.
        const maths::Vec4 hit = feeler.contact_pos();
        feeler.line().start =
            maths::Vec4(point->x, static_cast<float>(maths::X87(point->y) + height), point->z, point->w);
        feeler.line().end =
            maths::Vec4(position.x, static_cast<float>(maths::X87(position.y) + height), position.z, position.w);
        if (feeler.get_hit_shape(true, false) != 0) {
            return false;
        }
        entity()->at_point() = hit;
        entity()->at_point().y = static_cast<float>(maths::X87(entity()->at_point().y) + kStepUpLift);
        return true;
    }
    // Across from above the point to above the hit (the normal added): nothing in the way.
    auto w = static_cast<float>(maths::X87(feeler.surface_dir().w) + feeler.contact_pos().w);
    auto z = static_cast<float>(maths::X87(feeler.surface_dir().z) + feeler.contact_pos().z);
    auto y = static_cast<float>(maths::X87(feeler.contact_pos().y) + feeler.surface_dir().y);
    auto x = static_cast<float>(maths::X87(feeler.surface_dir().x) + feeler.contact_pos().x);
    feeler.line().start =
        maths::Vec4(point->x, static_cast<float>(maths::X87(point->y) + height), point->z, point->w);
    feeler.line().end = maths::Vec4(x, static_cast<float>(maths::X87(y) + height), z, w);
    if (feeler.get_hit_shape(true, false) != 0) {
        return false;
    }
    maths::Vec4& moved = entity()->at_point();
    moved = maths::Vec4(x, y, z, w);
    moved.y = static_cast<float>(maths::X87(moved.y) + kStepUpLift);
    return true;
}

} // namespace skater

