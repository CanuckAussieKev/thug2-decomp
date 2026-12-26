// The skater's collision feelers: the component's own feeler check (what was hit: skatable, vert, a wall), the
// side collisions that push the skater off walls, the rail and ground probes, and its script member functions.
//
// Float arithmetic follows the original's x87 code at 53-bit precision: intermediate results are doubles, rounded
// to float only where the original stores them.

#include "base/maths/x87.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <array>
#include <string>

#include "base/maths/maths.h"
#include "base/core/enum_ops.h"
#include "base/maths/mat4.h"
#include "base/maths/quat_rotation.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/model_component.h"
#include "engine/objects/entity.h"
#include "engine/objects/rail_manager.h"
#include "engine/objects/shadow_component.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/rider/career_physics.h"
#include "game/rider/collision_events.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/flip_and_rotate.h"
#include "game/rider/rider.h"
#include "game/rider/thaw_bmx.h"
#include "game/park_editing/park_editor.h"
#include "game/rider/skater_state.h"
#include "game/skate/career_moves.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "engine/render/coll_obj.h"
#include <gsl/pointers>

namespace skater {

using namespace physics;

namespace {
constexpr float kNoHitDistance = 999.0F;
constexpr int kSideHitMs = 500;
constexpr uint32_t kModel = 0x286A8D26; // Model

constexpr uint32_t kWallNonSkatableAngle = 0x3EEDE4D3; // Wall_Non_Skatable_Angle (degrees)
constexpr uint32_t kRight = 0x4B358AEB;                // Right
constexpr uint32_t kLedge = 0x315D9ED4;                // Ledge (a member function)
constexpr uint32_t kObjMoveToNode = 0x8819DD8B;        // Obj_MoveToNode (a member function)
constexpr uint32_t kMotion = 0x0A015E17;               // motion (a component)
constexpr uint32_t kShadow = 0x8A897DD2;               // Shadow (a component)
constexpr uint32_t kSkaterFlipAndRotate = 0x488AF07A;  // SkaterFlipAndRotate (a component)
constexpr uint32_t kNoReset = 0xD607E2E6;              // NoReset
constexpr uint32_t kOrient = 0x90A91232;               // orient
constexpr uint32_t kNose = 0x7F03932C;                 // nose
constexpr uint32_t kTail = 0x83C84BA2;                 // tail
constexpr uint32_t kLeft = 0x85981897;                 // left
constexpr uint32_t kAxisX = 0x7323E97C;                // x
constexpr uint32_t kAxisZ = 0x9D2D8850;                // z
constexpr uint32_t kOff = 0xD443A2BC;                  // Off
constexpr uint32_t kSideCollideHeight = 0xB45B39E2;    // Skater_side_collide_height
constexpr uint32_t kLip = 0xA549B57B;                  // Lip
constexpr uint32_t kLipHorizOffset = 0xB92CBE3B;       // SkateInAble_LipHorizOffset
constexpr uint32_t kLipDownOffset = 0xEFDFE781;        // SkateInAble_LipDownOffset
constexpr uint32_t kLipExtraHorizOffset = 0x108613CB;  // SkateInAble_LipExtraCheckHorizOffset
constexpr uint32_t kLipExtraDownOffset = 0xF9DC446D;   // SkateInAble_LipExtraCheckDownOffset
constexpr uint32_t kSidewaysShift = 0xC78EBE56;        // SkateInAble_HorizOffset
constexpr uint32_t kDownOffset = 0xFCA3378C;           // SkateInAble_DownOffset
constexpr uint32_t kCount = 0x7A26BB9D;                // count
constexpr uint32_t kAmmoMeterChange = 0x0C8E5500;      // ammo_meter_change (a script)
constexpr uint32_t kDir = 0x455485EF;                  // dir
constexpr uint32_t kUpLeft = 0xB7231A95;               // UpLeft
constexpr uint32_t kUpRight = 0xA50950C5;              // UpRight
constexpr uint32_t kDownLeft = 0xD8847EFA;             // DownLeft
constexpr uint32_t kDownRight = 0x786B8B68;            // DownRight
constexpr uint32_t kDown = 0xE3006FC4;                 // Down

// The feeler's hit (the feeler at +0xA8: its CollisionHit at +0xCC).

// Face flags (the feeler's hit).

constexpr float kRadiansPerDegree = 0.0174532924F; // 0x00645464
constexpr float kNearGroundReach = 16.0F;          // 0x00645D68
constexpr float kNearGroundHeight = 20.0F;         // 0x006486AC
constexpr float kRailEndDistance = 6.0F;           // 0x00646284
// The natas exit's turns about Y (radians; the code's immediates).
constexpr float kEighthTurn = 0.785398185F;     // 0x3F490FDB
constexpr float kQuarterTurn = 1.57079637F;     // 0x3FC90FDB
constexpr float kThreeEighthsTurn = 2.3561945F; // 0x4016CBE4
constexpr float kHalfTurn = 3.14159274F;        // 0x40490FDB


// 0x0057CB60 (GameObjects::GrindRailHub::get_absolute_pos): a rail node's position.
maths::Vec4 rail_node_position(void* manager, const void* node)
{
    maths::Vec4 position;
    static_cast<objects::GrindRailHub*>(manager)->get_absolute_pos(&position,
                                                                   static_cast<const objects::GrindPoint*>(node));
    return position;
}

} // namespace

// 0x005003A0 (the component's feelers, at +0xA8, are `this`)
bool SkaterPhysicsModule::Feelers::probe_touches_zone(render::FaceFlag ignore, render::FaceFlag require)
{
    auto* ray = &feeler;
    ray->change_strand(&probe_start, &probe_end);
    ray->set_excluded({.ignore = ignore, .require = require});
    // (round PHYS17: a career whose game's skater met only the static world - kStaticWorldOnly - leaves movables out)
    const bool movables = !skater::career_physics::differs(skater::career_physics::EngineDifference::kStaticWorldOnly);
    auto hit = static_cast<uint8_t>(ray->get_hit_shape(movables, false));
    if (hit == 0U) {
        return false;
    }
    if ((feeler.hit().object_checksum_ != 0U) && (feeler.hit().face_flag40_ != 0U)) {
        feeler.hit().unknown38 = 0;
    }
    const render::FaceFlag flags = feeler.hit().face_flags_;
    const float normal_y = feeler.surface_dir().y;
    hit_wall = 0;
    hit_vert = core::any(flags & render::FaceFlag::kVert) ? 1 : 0;
    bool skatable = false;
    // Skatable by its flag, or vert unless marked not skatable.
    if (core::any(flags & render::FaceFlag::kSkatable) || (!core::any(flags & render::FaceFlag::kNotSkatable) && core::any(flags & render::FaceFlag::kVert))) {
        skatable = true;
    } else if (core::any(flags & render::FaceFlag::kNotSkatable)) {
        skatable = false;
    } else if (core::any(flags & render::FaceFlag::kWall)) {
        hit_skatable = 0;
        hit_wall = 1;
        return true;
    } else {
        // Neither: skatable unless steeper than Wall_Non_Skatable_Angle (its sine above the normal's y).
        const maths::X87 limit =
            maths::x87fn::sin(maths::X87(skater::career_physics::fetch_float(kWallNonSkatableAngle)) * kRadiansPerDegree);
        skatable = !(limit > normal_y);
    }
    hit_skatable = skatable ? 1 : 0;
    return true;
}

// 0x00500020
bool SkaterPhysicsModule::can_grind_rail(const void* rail, const void* /*unused*/, bool any_time)
{
    using RailNode = objects::GrindPoint; // (its succ_ the next node, last_value_ the previous)
    const auto* node = static_cast<const RailNode*>(rail);
    // NOT ORIGINAL (round CAREERMOVES): no point rail (a rail of one node) in a ported career whose game had none
    // (career_moves.h)
    if (!node->last_value() && !node->succ() && !ported_career::move_allowed(ported_career::Move::kPointRail)) {
        return false;
    }
    objects::RiderPoseState* flags = state_;
    const RailNode* last = rail_.node;
    auto same_rail = [&] { return last == node || last == node->last_value() || last == node->succ(); };
    // In the air after a grind: not the same rail (or its neighbours) again.
    if (flags->cur_phase() == 1 && (flags->flag(PoseFlag::kFromAcidDrop).on != 0U) &&
        (flags->flag(PoseFlag::kJumpedOffRail).on != 0U) && same_rail()) {
        return false;
    }

    bool new_rail = false;
    if (!last) {
        new_rail = true;
    } else if (!same_rail()) {
        // Another rail. In a normal level always new; in a park only if its ends are all more than 6 from the last
        // one's (pieces' rails continuing this one end to end are no new rail).
        // (NOT ORIGINAL, round PHYSDIFF: always new in a career whose game asked the ends only in custom parks,
        // kNoRailEndDistanceCheck - in a park only: in a normal level THUG2's are always new already.)
        if (park_editing::ParkBuilderMode::sole()->editor_state() == kOff || !last->last_value() || !node->last_value() ||
            skater::career_physics::differs(skater::career_physics::EngineDifference::kNoRailEndDistanceCheck)) {
            new_rail = true;
        } else {
            // (Each pair in the original's order: this rail's end first, then the last one's.)
            auto between = [this](const void* from, const void* to) {
                const maths::Vec4 from_position = rail_node_position(rail_.manager, from);
                const maths::Vec4 to_position = rail_node_position(rail_.manager, to);
                return to_position - from_position;
            };
            const maths::Vec4 d1 = between(node, rail_.node);
            const maths::Vec4 d2 = between(node->last_value(), rail_.node);
            const RailNode* last_previous = rail_.node->last_value();
            const maths::Vec4 d3 = between(node, last_previous);
            last_previous = rail_.node->last_value();
            const maths::Vec4 d4 = between(node->last_value(), last_previous);
            new_rail = maths::x87fn::fabs(length_unrounded(d1)) > kRailEndDistance &&
                       maths::x87fn::fabs(length_unrounded(d2)) > kRailEndDistance &&
                       maths::x87fn::fabs(length_unrounded(d3)) > kRailEndDistance &&
                       maths::x87fn::fabs(length_unrounded(d4)) > kRailEndDistance;
        }
    }
    if (new_rail) {
        set_timed_flag(this, PoseFlag::kLipToAir, 1);
    }

    // The same rail: only after the wait since leaving it.
    if ((state_->flag(PoseFlag::kLipToAir).on == 0U) &&
        get_since(static_cast<uint32_t>(rail_.time)) <= static_cast<uint32_t>(rail_.wait)) {
        return false;
    }
    if (any_time) {
        return true;
    }
    flags = state_;
    if (flags->cur_phase() == 4) {
        return false;
    }
    // (On a vert wall, only while moving up.)
    if ((flags->flag(PoseFlag::kVertWall).on != 0U) && !(entity()->vel().y > 0.0F)) {
        return false;
    }
    return true;
}

// 0x005012B0
int SkaterPhysicsModule::near_ground(script::Struct* params, script::Script* /*script*/)
{
    const bool right = params->find_component(kRight) != nullptr;
    const objects::GameEntity* object = object_of(this);
    const maths::Vec4& side = core::at(object->basis_frame().row, 0);
    const maths::Vec4& position = object->at_point();
    const maths::X87 x = maths::X87(side.x) * kNearGroundReach; // (left unrounded)
    const float y = side.y * kNearGroundReach;
    const float z = side.z * kNearGroundReach;
    const float w = side.w * kNearGroundReach;
    maths::Vec4& start = feelers_.probe_start;
    maths::Vec4& end = feelers_.probe_end;
    // A feeler 20 up and down, a little to the side (Right: the other way).
    float origin_coord_x = 0.0F;
    float origin_coord_y = 0.0F;
    if (right) {
        origin_coord_x = static_cast<float>(position.x - x);
        origin_coord_y = position.y - y;
        start.z = position.z - z;
        start.w = position.w - w;
    } else {
        origin_coord_x = static_cast<float>(x + position.x);
        origin_coord_y = y + position.y;
        start.z = z + position.z;
        start.w = w + position.w;
    }
    start.x = origin_coord_x;
    start.y = origin_coord_y;
    start.y = start.y + kNearGroundHeight;
    end = start;
    end.y = end.y - kNearGroundHeight;
    return feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags) ? 1 : 0;
}

// 0x00500F10
int SkaterPhysicsModule::skate_in_able(script::Struct* params, script::Script* /*script*/)
{
    objects::GameEntity* object = object_of(this);
    maths::Vec4& start = feelers_.probe_start;
    maths::Vec4& end = feelers_.probe_end;
    // (each line's x - and across the skater its y - from an unrounded product, as the original's FPU code has them)
    if (params->has_bare_flag(kLip)) {
        // Down from just behind the position (back along up), then from a little further.
        float back = tuning_float_lookup(kLipHorizOffset, object);
        float down = tuning_float_lookup(kLipDownOffset, object);
        end = entity()->at_point();
        end.y = end.y - down;
        const maths::Vec4& up = core::at(entity()->basis_frame().row, 1);
        start.x = static_cast<float>(end.x - (maths::X87(back) * up.x));
        start.y = end.y - (back * up.y);
        start.z = end.z - (back * up.z);
        start.w = end.w - (back * up.w);
        if (!feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
            back = tuning_float_lookup(kLipExtraHorizOffset, object);
            down = tuning_float_lookup(kLipExtraDownOffset, object);
            const maths::Vec4& position = entity()->at_point();
            const maths::Vec4& up2 = core::at(entity()->basis_frame().row, 1);
            start.x = static_cast<float>(position.x - (maths::X87(back) * up2.x));
            start.y = position.y - (back * up2.y);
            start.z = position.z - (back * up2.z);
            start.w = position.w - (back * up2.w);
            end = start;
            end.y = end.y - down;
            if (!feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
                return 0;
            }
        }
        return (feelers_.hit_vert != 0U) ? 1 : 0;
    }
    // Across the skater: from `across` to one side (lowered) to as far to the other.
    const float across = tuning_float_lookup(kSidewaysShift, object);
    const maths::Vec4& side = core::at(entity()->basis_frame().row, 0);
    const maths::Vec4& position = entity()->at_point();
    maths::Vec4 near_side;
    near_side.x = static_cast<float>((maths::X87(across) * side.x) + position.x);
    near_side.y = static_cast<float>((maths::X87(across) * side.y) + position.y);
    near_side.z = (across * side.z) + position.z;
    near_side.w = (across * side.w) + position.w;
    const float down = tuning_float_lookup(kDownOffset, object);
    near_side.y = near_side.y - down;
    const maths::Vec4& side2 = core::at(entity()->basis_frame().row, 0);
    const maths::X87 twice = maths::X87(across) + across;
    maths::Vec4 far_side;
    far_side.x = static_cast<float>(near_side.x - (twice * side2.x));
    far_side.y = near_side.y - static_cast<float>(twice * side2.y);
    far_side.z = near_side.z - static_cast<float>(twice * side2.z);
    far_side.w = near_side.w - static_cast<float>(twice * side2.w);
    if (params->has_bare_flag(kLeft)) {
        start = near_side;
        end = far_side;
    } else {
        start = far_side;
        end = near_side;
    }
    if (!feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
        return 0;
    }
    return (feelers_.hit_vert != 0U) ? 1 : 0;
}

// 0x005013E0
int SkaterPhysicsModule::set_ammo(script::Struct* params, script::Script* /*script*/)
{
    int& ammo = projectiles_.ammo;
    const int before = ammo;
    params->fetch_int_value(uint32_t{0}, &ammo, 0); // (the unnamed integer)
    const int change = ammo - before;
    gsl::owner<script::Struct*> changed = script::new_struct();
    changed->put_int(checksums::Name{kCount}, change); // (on a null structure if out of memory, as the original)
    script::end_child_scripts_of_entity_by_name(object_of(this), kAmmoMeterChange, nullptr);
    object_of(this)->spawn_script(kAmmoMeterChange, changed, 0, false);
    if (changed) {
        changed->get_clear();
        script::delete_struct(changed);
    }
    return 1;
}

// 0x005014E0 (some turns by Mat4::RotateY, the others by a rotation matrix and D3DXMatrixMultiply, as the original
// has them)
int SkaterPhysicsModule::check_natas_exit_direction(script::Struct* params, script::Script* /*script*/)
{
    uint32_t dir = 0; // (left as it was on the stack without one, in the original)
    params->read_hash_value(kDir, &dir, 1);
    maths::Mat4 exit_frame;
    exit_frame =
        core::down_cast<objects::GameEntity>(core::down_cast<objects::Rider>(object_of(this))->get_skater_camera())
            ->basis_frame();
    switch (dir) {
    case kDownRight:
        exit_frame.rotate_y(kEighthTurn);
        break;
    case kRight:
        exit_frame.rotate_y(kQuarterTurn);
        break;
    case kLeft:
        exit_frame.rotate_y(-kQuarterTurn);
        break;
    case kUpRight:
        exit_frame.rotate_y(kThreeEighthsTurn);
        break;
    case kDown:
        exit_frame.rotate_y(0.0F);
        break;
    default: { // UpLeft, DownLeft; Up and anything else half a turn
        const float down_left_turn = dir == kDownLeft ? -kEighthTurn : kHalfTurn;
        const float turn = dir == kUpLeft ? -kThreeEighthsTurn : down_left_turn;
        maths::Mat4 rotation;
        maths::matrix_multiply(&exit_frame, &exit_frame, &maths::make_yaw_matrix(rotation, turn));
        break;
    }
    }
    entity()->basis_frame() = exit_frame;
    return 1;
}

// 0x00501600
int SkaterPhysicsModule::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script)
{
    if (name == kLedge) {
        return (on_ledge_ != 0U) ? 1 : 0;
    }
    if (name != kObjMoveToNode) {
        // Not original - THAW's bike member functions (SkaterOnBike, IsSkaterOnBike...: game/rider/thaw_bmx.h)
        // while [features] thaw_bmx is on.
        // Original behaviour: any other name isn't this component's (2).
        if (thaw_bmx::is_switched_on()) {
            return thaw_bmx::invoke_method_by_name(this, name, params, script);
        }
        return 2;
    }
    // Obj_MoveToNode: the motion component moves the skater; then everything that follows the position is put there.
    objects::GameEntity* object = object_of(this);
    objects::ObjectModule* motion = object->fetch_module(kMotion);
    const bool moved = motion->invoke_method_by_name(kObjMoveToNode, params, script) != 0;
    ground_.display_matrix = entity()->basis_frame();
    auto* shadow = core::down_cast<objects::GroundShadowModule>(object_of(this)->fetch_module(kShadow));
    shadow->change_place(&entity()->at_point());
    shadow->set_normal(&core::at(entity()->basis_frame().row, 1));
    frame_.safe_pos = entity()->at_point();
    entity()->old_pos() = entity()->at_point();
    object_of(this)->mark_jumped_ahead(true);
    if (entity()->is_local_skater() != 0U) {
        // (the skater's camera follows at once)
        void* camera = core::down_cast<objects::Rider>(object_of(this))->get_skater_camera();
        if (camera) {
            static_cast<objects::GameEntity*>(camera)->tick_frame();
        }
    }
    if (!params->has_bare_flag(kNoReset)) {
        feelers_.floor_feeler.hit().face_flag40_ = 0;
        entity()->vel() = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        physics::change_phase(this, 0);
        set_timed_flag(this, PoseFlag::kFlipped,
                       static_cast<uint8_t>(!core::down_cast<objects::Rider>(entity())->traits().goofy()));
        core::down_cast<objects::RiderSpinAndFlip>(object_of(this)->fetch_module(kSkaterFlipAndRotate))
            ->apply_flip_to_anims();
    } else if (params->has_bare_flag(kOrient)) {
        // The horizontal speed kept, along the new facing.
        maths::Vec4& velocity = entity()->vel();
        const float upward = velocity.y;
        velocity.y = 0.0F;
        objects::GameEntity* skater = object_of(this);
        auto speed = static_cast<float>(length_unrounded(skater->vel()));
        skater->vel() = core::at(skater->basis_frame().row, 2) * speed;
        entity()->vel().y = upward;
    }
    return moved ? 1 : 0;
}

// 0x005009C0
void SkaterPhysicsModule::find_nearest_wall_side()
{
    render::ProbeRay feeler;
    nearest_wall_side_ = 0;
    feeler.line().start = entity()->at_point();
    float nearest = kNoHitDistance;
    // Each end and side of the board: 12 along the forward or side row.
    struct FeelerSide {
        uint32_t side;
        uint32_t axis;
        float distance;
    };
    static const auto kSides = std::to_array<FeelerSide>({{.side = kNose, .axis = kAxisZ, .distance = 12.0F},
                                                          {.side = kTail, .axis = kAxisZ, .distance = -12.0F},
                                                          {.side = kLeft, .axis = kAxisX, .distance = 12.0F},
                                                          {.side = kRight, .axis = kAxisX, .distance = -12.0F}});
    for (const auto& side : kSides) {
        const maths::Vec4& row = side.axis == kAxisX ? core::at(entity()->basis_frame().row, 0) : core::at(entity()->basis_frame().row, 2);
        const maths::Vec4& start = feeler.line().start;
        const maths::X87 distance = side.distance;
        maths::Vec4& end = feeler.line().end;
        end.x = static_cast<float>((distance * row.x) + start.x);
        end.y = static_cast<float>((distance * row.y) + start.y);
        end.z = static_cast<float>((distance * row.z) + start.z);
        end.w = static_cast<float>((distance * row.w) + start.w);
        if ((feeler.get_hit_shape(true, false) != 0) && feeler.reach() < nearest) {
            nearest = feeler.reach();
            nearest_wall_side_ = side.side;
        }
    }
}

// 0x00501C90
void SkaterPhysicsModule::check_side_feeler(const maths::Vec4* start, const maths::Vec4* end, uint32_t side)
{
    // (The original's loop over the other three sides checks the opposite side's time each time round.)
    // (NOT ORIGINAL, round PHYSDIFF: no such test in a career whose game had none, kSideFeelersEverySide.)
    const bool every_side =
        skater::career_physics::differs(skater::career_physics::EngineDifference::kSideFeelersEverySide);
    for (uint32_t other = 0; other < 4 && !every_side; ++other) {
        if (other != side && get_since(static_cast<uint32_t>(core::at(side_hit_times_, side ^ 1))) > kSideHitMs) {
            return;
        }
    }
    feelers_.probe_start = *start;
    feelers_.probe_end = *end;
    if (!feelers_.probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
        return;
    }
    maths::Vec4& sum = side_.normal_sum;
    const maths::Vec4& normal = feelers_.feeler.surface_dir();
    sum.x = normal.x + sum.x;
    sum.y = normal.y + sum.y;
    sum.z = normal.z + sum.z;
    sum.w = normal.w + sum.w;
    side_.nearest = std::min(side_.nearest, feelers_.feeler.reach());
    core::at(side_hit_times_, side) = get_now();
}

// 0x005055B0
void SkaterPhysicsModule::check_side_feelers()
{
    if (side_.reach == 0.0F || side_.push == 0.0F) {
        return;
    }
    side_.normal_sum = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    side_.nearest = 1.0F;
    // The feelers start at the side collision height up the skater.
    const objects::GameEntity* object = object_of(this);
    const maths::X87 height = skater::career_physics::fetch_float(kSideCollideHeight);
    const maths::Vec4& up = core::at(object->basis_frame().row, 1);
    const maths::Vec4& position = entity()->at_point();
    maths::Vec4 base;
    base.x = static_cast<float>((height * up.x) + position.x);
    base.y = static_cast<float>(height * up.y) + position.y;
    base.z = static_cast<float>(height * up.z) + position.z;
    base.w = static_cast<float>(height * up.w) + position.w;
    const maths::Vec4 start = base;
    // Sides 0 and 1: along the side row and back; 2 and 3: along the forward row and back.
    for (uint32_t side = 0; side < 4; ++side) {
        const maths::Vec4& row = side < 2 ? core::at(entity()->basis_frame().row, 0) : core::at(entity()->basis_frame().row, 2);
        const maths::X87 reach = side_.reach;
        auto x = static_cast<float>(reach * row.x);
        auto y = static_cast<float>(reach * row.y);
        auto z = static_cast<float>(reach * row.z);
        const maths::X87 w = reach * row.w; // (left unrounded)
        maths::Vec4 end;
        if (side % 2 == 0) {
            end.x = x + base.x;
            end.y = y + base.y;
            end.z = z + base.z;
            end.w = static_cast<float>(w + base.w);
        } else {
            end.x = base.x - x;
            end.y = base.y - y;
            end.z = base.z - z;
            end.w = static_cast<float>(base.w - w);
        }
        check_side_feeler(&start, &end, side);
        if (collision_events::get_on()) { // (not original: round TWINTH14 - the twin's sf= notes)
            collision_events::note_step_field(this, "sf",
                                              "side:" + std::to_string(side) +
                                                  ";sum:" + collision_events::bits_text(side_.normal_sum) +
                                                  ";near:" + collision_events::bits_text(side_.nearest));
        }
    }
    if (side_.nearest == 1.0F) { // (nothing hit: still 1)
        return;
    }
    // Pushed off by the walls hit, the nearer the harder; turned along a wall it faces into.
    maths::Vec4& push = side_.normal_sum;
    // (x87 at the precision in force, 0x00505890-0x005058A5: 1 - nearest rounded, then times the push - at the game
    // thread's 24 bits each a float's; round TWINTH15, it was worked in doubles: the THPS3 twin's rio K 4950, the push an
    // ulp apart, THPS3.exe 0x004A1D53-0x004A1D68 being the same code)
    set_length(push, static_cast<float>((maths::X87(1.0F) - side_.nearest) * side_.push));
    if (collision_events::get_on()) { // (not original: round TWINTH14)
        collision_events::note_step_field(this, "sf", "push:" + collision_events::bits_text(push));
    }
    maths::Vec4& velocity = entity()->vel();
    velocity.x = push.x + velocity.x;
    velocity.y = push.y + velocity.y;
    velocity.z = push.z + velocity.z;
    velocity.w = push.w + velocity.w;
    const maths::Vec4 pushed = entity()->vel(); // (not original: round TWINTH14 - for the note)
    entity()->vel().align_to_plane(ground_.floor_normal);
    if (collision_events::get_on()) { // (not original: round TWINTH14)
        collision_events::note_step_field(this, "sf",
                                          "pv:" + collision_events::bits_text(pushed) +
                                              ";al:" + collision_events::bits_text(entity()->vel()));
    }
    object = object_of(this);
    const maths::Vec4& forward = core::at(object->basis_frame().row, 2);
    const maths::Vec4& normal = feelers_.feeler.surface_dir();
    const maths::X87 into = (maths::X87(forward.z) * normal.z) + (maths::X87(forward.y) * normal.y) +
                        (maths::X87(forward.x) * normal.x);
    if (!(into < 0.0)) {
        return;
    }
    maths::Vec4 along = forward;
    along.align_to_plane(normal);
    // (NOT ORIGINAL, round PHYS11: unclamped in a career whose game took acos so - career_physics.h
    // kTurnAngleAcosUnclamped: NaN, the sign +1 and the whole turn.)
    auto angle = static_cast<float>(skater::career_physics::turn_around_axis(
        core::at(entity()->basis_frame().row, 2), along, core::at(entity()->basis_frame().row, 1)));
    if (collision_events::get_on()) { // (not original: round TWINTH14)
        collision_events::note_step_field(this, "sf", "angle:" + collision_events::bits_text(angle));
    }
    const maths::X87 turn = maths::X87(maths::get_sign(angle)) * side_.turn * frame_.length;
    auto step = static_cast<float>(turn);
    if (maths::x87fn::fabs(maths::X87(angle)) < maths::x87fn::fabs(turn)) {
        // (NOT ORIGINAL, round TWINTH14: through the rate in a career whose game took it so - kTurnLastStepThroughRate)
        step = skater::career_physics::last_turn_step(angle, frame_.length);
    }
    entity()->basis_frame().yaw_locally(step);
    ground_.display_matrix.yaw_locally(step);
    if (collision_events::get_on()) { // (not original: round TWINTH14)
        collision_events::note_step_field(this, "sf",
                                          "step:" + collision_events::bits_text(step) + ";facing:" +
                                              collision_events::bits_text(core::at(entity()->basis_frame().row, 2)));
    }
}

// 0x005054A0
bool SkaterPhysicsModule::apply_model_rotations()
{
    auto* model = core::down_cast<objects::MeshInstanceModule>(object_of(this)->fetch_module(kModel)); // (Model)
    if (!core::at(model->twist_rate(), 0).active_ && !core::at(model->twist_rate(), 1).active_ &&
        !core::at(model->twist_rate(), 2).active_) {
        return false;
    }
    objects::GameEntity* object = object_of(this);
    maths::Vec4 axis = core::at(object->basis_frame().row, 1);
    model->get_draw_matrix(&object->basis_frame());
    objects::ModelSpinAxis* y_rotation = &core::at(model->twist_rate(), 1);
    const float angle = bearing(*y_rotation);
    if (angle != 0.0F) {
        // The velocity turned with the model about the up axis.
        maths::Vec4& velocity = entity()->vel();
        maths::QuatRotation rotation{};
        maths::QuatRotation* quat = &rotation;
        quat->init_from_axis_angle(axis, angle);
        velocity = *quat->spin_by(&axis, velocity);
    }
    ground_.display_matrix = entity()->basis_frame();
    get_clear(core::at(model->twist_rate(), 0));
    get_clear(*y_rotation);
    get_clear(core::at(model->twist_rate(), 2));
    return true;
}

} // namespace skater
