// The motion component (GameObjects::KinematicsModule, motion.h): its update, moving to points, following paths of nodes and
// following a leader's trail.

#include <cmath>
#include <cstdint>
#include <array>
#include <span>
#include <gsl/assert>

#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "base/maths/random.h"
#include "base/maths/vec4.h"
#include "engine/objects/emitter_object.h"
#include "engine/objects/lock_obj.h"
#include "engine/objects/motion.h"
#include "engine/objects/motion_internal.h"
#include "engine/objects/motion_path.h"
#include "engine/objects/path_follower.h"
#include "engine/objects/path_manager.h"
#include "engine/objects/smtptr.h"
#include "engine/script/cscript.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/maths/maths.h"

namespace objects {

using namespace motion_detail;

namespace {
constexpr double kHalf = 0.5;
constexpr uint32_t kMaxPlayerIdent = 15;

constexpr uint32_t kSpawnObjScript = 0x3AEFE377;  // SpawnObjScript
constexpr uint32_t kSwitchObjScript = 0x86125749; // switchobjscript
constexpr uint32_t kParamsName = 0x7031F10C;      // Params
constexpr uint32_t kOriginalNode = 0x422E1FCE;    // originalnode
constexpr uint32_t kRange = 0x6C78A5B6;           // Range
constexpr uint32_t kOb = 0xFFFF9A1C;              // ob
constexpr uint32_t kInches = 0xF915B4F3;          // inches
constexpr uint32_t kDistance = 0xE36D657E;        // distance
constexpr uint32_t kOrientY = 0xE19E310A;         // OrientY
constexpr uint32_t kPedLogic = 0x6EFDDFB8;        // the pedlogic component

// The velocity of a step from where the object was (`back`: minus that position) to where it is now: x from the
// unrounded difference and reciprocal, the others from the rounded ones (as the original's x87 code).
void set_step_velocity(GameEntity* object, std::span<const float, 4> back, float frame_time)
{
    const maths::Vec4& pos = object->at_point();
    const double x = static_cast<double>(core::at(back, 0)) + pos.x;
    auto y = static_cast<float>(static_cast<double>(core::at(back, 1)) + pos.y);
    auto z = static_cast<float>(static_cast<double>(core::at(back, 2)) + pos.z);
    auto w = static_cast<float>(static_cast<double>(core::at(back, 3)) + pos.w);
    const double inverse = 1.0 / static_cast<double>(frame_time);
    auto rounded = static_cast<float>(inverse);
    maths::Vec4& vel = object->vel();
    vel.z = static_cast<float>(static_cast<double>(z) * rounded);
    vel.w = static_cast<float>(static_cast<double>(w) * rounded);
    vel.x = static_cast<float>(x * inverse);
    vel.y = static_cast<float>(static_cast<double>(y) * rounded);
}

// Minus the object's position (the start of a step).
void get_back(const GameEntity* object, std::span<float, 4> back)
{
    core::at(back, 0) = -object->at_point().x;
    core::at(back, 1) = -object->at_point().y;
    core::at(back, 2) = -object->at_point().z;
    core::at(back, 3) = -object->at_point().w;
}

// The node a path follower is headed for (kMotionFollowingPath and a follower), or 0; and its last node.
uint32_t path_node(const KinematicsModule* motion)
{
    if (((motion->motion_flags() & kMotionFollowingPath) == 0U) || !motion->path_follower()) {
        return 0;
    }
    return motion->path_follower()->list_link();
}
uint32_t path_last_node(const KinematicsModule* motion)
{
    if (((motion->motion_flags() & kMotionFollowingPath) == 0U) || !motion->path_follower()) {
        return 0;
    }
    return motion->path_follower()->last_node();
}

} // namespace

// --- the update ---

// 0x004270E0
void KinematicsModule::tick_frame()
{
    step_seconds_ = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    if (motion_flags_ != 0U) {
        if ((motion_flags_ & kMotionHovering) != 0U) {
            entity()->at_point().y = hover_.base;
            update_hover();
        }
        if ((motion_flags_ & kMotionRotateAxes) != 0U) {
            update_rotations();
        }
        if ((motion_flags_ & kMotionTurning) != 0U) {
            update_turn();
        }
        // NOT ORIGINAL - a jump (Obj_Jump) owns the object's height while it lasts: a move, path or leader running
        // alongside gives the x and z only. The original lets the move set the height every frame, so a jump started
        // during an Obj_MoveToNode lost all but one frame's rise and landed at once (THPS4's College tennis ball - its
        // script moves the ball to the other player and jumps it there, Sch_TP_TennisBallMoveScript - rolled along
        // the ground). THPS4's engine keeps the jump's own height and puts it on the object after the move (Skate4.exe
        // 0x004A1840: the jump at 0x004A15C0, then y = the jump's). No THUG2 script jumps an object it moves this way
        // (Sk5_PedSkater's jumps move with the ped logic, which leaves the height alone), so THUG2's own objects
        // behave as before. Original behaviour: the height saved / restored below is not.
        const bool jump_owns_height = (motion_flags_ & kMotionJumping) != 0U;
        const float height = entity()->at_point().y;
        if ((motion_flags_ & kMotionMoving) != 0U) {
            if (update_move_to()) {
                motion_flags_ &= ~kMotionMoving;
            }
        } else if ((motion_flags_ & kMotionFollowingPath) != 0U) {
            update_path();
        } else if ((motion_flags_ & kMotionFollowingLeader) != 0U) {
            update_follow_leader();
        }
        if (jump_owns_height) {
            entity()->at_point().y = height;
        }
        if ((motion_flags_ & kMotionJumping) != 0U) {
            update_jump();
            entity()->at_point() = jump_.pos;
        }
    }
    // The ground offset (Obj_StickToGround's height to make up), eased in.
    if (!(std::fabs(ground_offset_) > 0.0F)) {
        ground_speed_ = 0.0F;
    } else {
        const bool up = ground_offset_ > 0.0F;
        const float acceleration = up ? 384.0F : -384.0F;
        if (up != (ground_speed_ > 0.0F)) {
            ground_speed_ = 0.0F;
        }
        const double change = static_cast<double>(acceleration) * step_seconds_;
        auto step = static_cast<float>(((kHalf * change) + ground_speed_) * step_seconds_);
        ground_speed_ = static_cast<float>(change + ground_speed_);
        // (past the offset: the rest of it, and no more speed; a NaN step goes as it is)
        if (up ? step > ground_offset_ : step < ground_offset_) {
            ground_speed_ = 0.0F;
            step = ground_offset_;
        }
        entity()->at_point().y = static_cast<float>(static_cast<double>(step) + entity()->at_point().y);
        ground_offset_ = static_cast<float>(static_cast<double>(ground_offset_) - step);
    }
    if (entity()->ident() > kMaxPlayerIdent) {
        entity()->display_matrix() = entity()->basis_frame();
    }
}

// 0x00424200
bool KinematicsModule::update_move_to()
{
    std::array<float, 4> back{};
    get_back(entity(), back);
    if (!(move_.acceleration == 0.0F)) {
        const double speed = (frame_clock::get_slomo_frame_seconds() * 60.0 * move_.acceleration) + move_speed_;
        move_speed_ = static_cast<float>(speed);
        if (speed >= move_.max_speed) { // (not with a NaN)
            move_speed_ = move_.max_speed;
            move_.acceleration = 0.0F;
        }
    }
    const double done = (static_cast<double>(move_speed_) * step_seconds_) + move_.done;
    move_.done = static_cast<float>(done);
    maths::Vec4& pos = entity()->at_point();
    if (done >= move_.distance) {
        pos = move_.target;
        if (move_.arrive_node != 0U) {
            arrive_at_node(move_.arrive_node);
        }
        entity()->vel() = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        return true;
    }
    // (the fraction of the way rounded to a float; x and y through rounded products, z through an unrounded one)
    const double dx = static_cast<double>(move_.target.x) - move_start_.x;
    const double dy = static_cast<double>(move_.target.y) - move_start_.y;
    auto dz = static_cast<float>(static_cast<double>(move_.target.z) - move_start_.z);
    auto dw = static_cast<float>(static_cast<double>(move_.target.w) - move_start_.w);
    auto fraction = static_cast<float>(done / move_.distance);
    auto x = static_cast<float>(dx * fraction);
    auto y = static_cast<float>(dy * fraction);
    auto w = static_cast<float>(static_cast<double>(dw) * fraction);
    pos.z = static_cast<float>((static_cast<double>(dz) * fraction) + move_start_.z);
    pos.w = static_cast<float>(static_cast<double>(w) + move_start_.w);
    pos.x = static_cast<float>(static_cast<double>(x) + move_start_.x);
    pos.y = static_cast<float>(static_cast<double>(y) + move_start_.y);
    set_step_velocity(entity(), back, step_seconds_);
    return false;
}

// 0x00426E70
void KinematicsModule::update_path()
{
    if (entity()->fetch_module(kPedLogic)) {
        return;
    }
    std::array<float, 4> back{};
    get_back(entity(), back);
    update_path_speed();
    if (!(path_.speed == 0.0F)) {
        maths::Mat4& matrix = entity()->basis_frame();
        const maths::Vec4* along =
            ((motion_flags2_ & kMotion2NoPathHeading) != 0U) ? nullptr : &core::at(matrix.row, 2);
        if (path_follower_->tick_frame(static_cast<float>(static_cast<double>(step_seconds_) * path_.speed), along)) {
            motion_flags_ &= ~kMotionFollowingPath;
            path_.speed = 0.0F;
        }
        if ((motion_flags2_ & kMotion2NoPathHeading) == 0U) {
            path_follower_->get_heading(&core::at(matrix.row, 2));
            if (((motion_flags2_ & kMotion2LevelHeading) != 0U) && !(core::at(matrix.row, 2).y == 0.0F)) {
                core::at(matrix.row, 2).y = 0.0F;
                core::at(matrix.row, 2).make_unit();
            }
            if ((motion_flags2_ & kMotion2StickToGround) == 0U) {
                core::at(matrix.row, 0) = maths::cross_vec(core::at(matrix.row, 1), core::at(matrix.row, 2));
                core::at(matrix.row, 0).make_unit();
                core::at(matrix.row, 2) = maths::cross_vec(core::at(matrix.row, 0), core::at(matrix.row, 1));
                core::at(matrix.row, 2).make_unit();
            }
        }
        const float height = entity()->at_point().y;
        entity()->at_point() = path_follower_->at_point();
        if ((motion_flags2_ & kMotion2StickToGround) != 0U) {
            entity()->at_point().y = height;
            stick_to_ground();
        } else if ((motion_flags2_ & kMotion2ConstantHeight) != 0U) {
            entity()->at_point().y = height;
        }
    }
    set_step_velocity(entity(), back, step_seconds_);
}

// 0x004246A0
void KinematicsModule::update_follow_leader()
{
    leader_.trail->tick_frame();
    const float height = entity()->at_point().y;
    leader_.trail->fetch_place(&entity()->at_point(), &entity()->basis_frame());
    if (leader_.leave_y_unaffected) {
        entity()->at_point().y = height;
    }
}

// --- paths ---

// 0x00423FC0
void KinematicsModule::start_path(uint32_t node)
{
    if (path_group_) {
        path_group_->drop_out(entity());
    }
    path_group_ = PathManager::sole()->add_to_path(entity(), node);
    init_path_follower(entity());
    path_follower_->kickoff(node, &entity()->at_point());
}

// 0x00424020
void KinematicsModule::arrive_at_node(uint32_t node)
{
    script::Struct* node_struct = level_nodes::fetch_vertex(node, false);
    list_link_ = node;
    uint32_t script = 0;
    if (node_struct->read_hash_value(kSpawnObjScript, &script, 0)) {
        script::Struct* params = nullptr;
        node_struct->read_sub_struct(kParamsName, &params, 0);
        entity()->spawn_script(script, params, 0, false);
        return;
    }
    if (node_struct->read_hash_value(kSwitchObjScript, &script, 0)) {
        script::Struct* params = nullptr;
        node_struct->read_sub_struct(kParamsName, &params, 0);
        entity()->replace_script(script, params);
    }
}

// 0x00424180
void KinematicsModule::follow_path_linked(script::Struct* params, script::Script* /*script*/)
{
    const uint32_t node = params->has_bare_flag(kOriginalNode) ? own_node_name_ : list_link_;
    const uint32_t links = level_nodes::get_link_count(node);
    if (links == 0U) {
        return;
    }
    uint32_t next = 0;
    if (static_cast<int>(links) > 1 && ((motion_flags2_ & kMotion2RandomLinks) != 0U)) {
        next = level_nodes::fetch_link(node, maths::rnd(static_cast<int>(links)));
    } else {
        next = level_nodes::fetch_link(node, 0);
    }
    start_path(next);
    motion_flags_ = (motion_flags_ & ~kMotionMoving) | kMotionFollowingPath;
}

// 0x004244C0
GameEntity* KinematicsModule::get_next_obj_on_path(float range)
{
    if (!path_group_) {
        return nullptr;
    }
    const std::span<const SharedRef<Entity>> slots = path_group_->slots();
    const int count = path_group_->extent();
    GameEntity* nearest = nullptr;
    float nearest_distance = 0.0F; // (only read once there is a nearest)
    for (int k = 0; k < count; ++k) {
        const SharedRef<Entity>* slot = &core::at(slots, k);
        auto* other = core::down_cast<GameEntity>(slot->get_pull());
        if (!other || other == entity()) {
            continue;
        }
        const maths::Vec4& at = core::at(entity()->basis_frame().row, 2);
        const maths::Vec4& other_at = core::at(other->basis_frame().row, 2);
        // (facing the same way, and ahead)
        const double facing = ((static_cast<double>(at.z) * other_at.z) + (static_cast<double>(at.y) * other_at.y)) +
                              (static_cast<double>(at.x) * other_at.x);
        if (!(facing >= 0.0)) {
            continue;
        }
        const double ahead = (((static_cast<double>(other->at_point().z) - entity()->at_point().z) * at.z) +
                              ((static_cast<double>(other->at_point().y) - entity()->at_point().y) * at.y)) +
                             ((static_cast<double>(other->at_point().x) - entity()->at_point().x) * at.x);
        if (!(ahead >= 0.0)) {
            continue;
        }
        // (both on the same segment: headed for the same node - and if that's the same, from the same one)
        auto* other_motion = core::down_cast<KinematicsModule>(other->fetch_module(kType));
        if (path_node(other_motion) == path_node(this)) {
            other_motion = core::down_cast<KinematicsModule>(other->fetch_module(kType));
            if (path_last_node(other_motion) != path_last_node(this)) {
                continue;
            }
        }
        const double dx = static_cast<double>(entity()->at_point().x) - other->at_point().x;
        const double dy = static_cast<double>(entity()->at_point().y) - other->at_point().y;
        const double dz = static_cast<double>(entity()->at_point().z) - other->at_point().z;
        const double distance = std::sqrt(((dz * dz) + (dy * dy)) + (dx * dx));
        if (!(distance <= range)) {
            continue;
        }
        if (nearest && !(distance < nearest_distance)) {
            continue;
        }
        nearest_distance = static_cast<float>(distance);
        nearest = other;
    }
    return nearest;
}

// 0x004246F0
void KinematicsModule::trail_behind_lead(script::Struct* params)
{
    if (params->has_bare_flag(kOff)) {
        motion_flags_ &= ~kMotionFollowingLeader;
        if (FollowTrail* trail = leader_.trail) {
            // (its destructor: the empty 0x005480A0)
            memory::Hub::dealloc(trail);
            leader_.trail = nullptr;
        }
        return;
    }
    leader_.leave_y_unaffected = params->has_bare_flag("LeaveYUnaffected");
    motion_flags_ = (motion_flags_ & ~kMotionMoving) | kMotionFollowingLeader;
    core::down_cast<PinnedObjectModule>(entity()->fetch_module(kLockObj))->lock_flags() &= ~kLockFlagLocked;
    if (!leader_.trail) {
        void* memory = memory::alloc_zeroed(sizeof(FollowTrail));
        leader_.trail = memory ? memory::construct_in<FollowTrail>(memory) : nullptr;
    }
    Expects(leader_.trail != nullptr);
    leader_.trail->get_reset();
    float distance = 0.0F;
    params->fetch_float(kDistance, &distance, 0);
    leader_.trail->set_reach(distance);
    uint32_t leader = 0;
    params->read_hash_value(kName, &leader, 0);
    leader_.trail->set_entity_key(leader);
    if (params->has_bare_flag(kOrientY)) {
        leader_.trail->set_free_facing(true);
    }
}

// --- script member functions ---

// 0x00425150
bool KinematicsModule::obj_get_next_obj_on_path(script::Struct* params, script::Script* script)
{
    float range = 100.0F;
    params->fetch_float(kRange, &range, 0);
    range = static_cast<float>(static_cast<double>(range) * maths::kInchesPerFoot); // (feet)
    script->args()->erase_module(kOb);
    if (const GameEntity* next = get_next_obj_on_path(range)) {
        script->args()->put_name_key(checksums::Name{kOb}, next->ident());
    }
    return true;
}

// 0x004251C0
bool KinematicsModule::obj_set_path_turn_dist(script::Struct* params, script::Script* /*script*/)
{
    float distance = 0.0F; // (the original's is whatever its stack slot held: only read once found)
    if (params->fetch_float(0U, &distance, 0)) {
        if (!params->has_bare_flag(kInches)) {
            distance = static_cast<float>(static_cast<double>(distance) * maths::kInchesPerFoot);
        }
        init_path_follower(entity());
        path_follower_->set_corner_distance(distance);
    }
    return true;
}

// 0x00425220
bool KinematicsModule::obj_follow_path(script::Struct* params, script::Script* /*script*/)
{
    motion_flags2_ &= ~kMotion2StoppedOnPath;
    uint32_t node = 0;
    if (params->read_hash_value(kName, &node, 0)) {
        start_path(node);
        motion_flags_ = (motion_flags_ & ~kMotionMoving) | kMotionFollowingPath;
    }
    return true;
}

// 0x00425270
bool KinematicsModule::obj_follow_path_linked(script::Struct* params, script::Script* script)
{
    motion_flags2_ &= ~kMotion2StoppedOnPath;
    follow_path_linked(params, script);
    return true;
}

// 0x00425290
bool KinematicsModule::obj_follow_path_stored(script::Struct* /*params*/, script::Script* /*script*/)
{
    // (NOT ORIGINAL, round C4ANIMALS: as Obj_LookAtNodeStored - no node stored, Obj_StoreNode run before the object
    // was on a path, is no path to start; the original started one from the missing node.)
    if (!level_nodes::node_exists(stored_.node)) {
        return true;
    }
    start_path(stored_.node);
    motion_flags_ = (motion_flags_ & ~kMotionMoving) | kMotionFollowingPath;
    return true;
}

// 0x004252C0
bool KinematicsModule::obj_follow_leader(script::Struct* params, script::Script* /*script*/)
{
    trail_behind_lead(params);
    return true;
}

} // namespace objects

