// The motion component (GameObjects::KinematicsModule, motion.h): jumping, sticking to the ground, and moving to points
// (Obj_MoveTo*, Obj_MoveForward / Left, obj_skip_to_restart).

#include "base/maths/x87.h"
#include "base/maths/speed_units.h"
#include <cmath>
#include <cstdint>
#include <array>

#include "base/maths/random.h"
#include "base/maths/vec4.h"
#include "engine/render/coll_obj.h"
#include "engine/render/coll_tests.h"
#include "engine/render/coll_tri.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/motion.h"
#include "engine/objects/motion_internal.h"
#include "engine/script/cscript.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "engine/script/script_errors.h"
#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/maths/maths.h"

namespace objects {

using namespace motion_detail;

namespace {
constexpr maths::X87 kStepDistance = 2.0;
constexpr float kHalf = 0.5F;
constexpr float kTwo = 2.0F;

constexpr uint32_t kDistAbove = 0xA8A5A3C7;    // DistAbove
constexpr uint32_t kDistBelow = 0x182D87A7;    // DistBelow
constexpr uint32_t kTime = 0x906B67BA;         // time
constexpr uint32_t kAcceleration = 0x85894A84; // Acceleration
constexpr uint32_t kOrient = 0x90A91232;       // orient
constexpr uint32_t kDist = 0x7E832F08;         // dist
constexpr uint32_t kLinkNum = 0xE85997D0;      // LinkNum
constexpr uint32_t kRandomLink = 0x90A1C52A;   // randomlink
constexpr uint32_t kModel = 0x286A8D26;        // the model component


// A vertex of a collision object in the world.
maths::Vec4 vertex_position3(render::HitMesh* object, int vertex) { return object->read_vertex_point(vertex); }

} // namespace

// 0x00425CB0
bool get_ground_hit(std::array<maths::Vec4, 3>& triangle, const maths::Vec4* end, const maths::Vec4* start, maths::Vec4* out)
{
    const maths::Vec4 along = {.x = static_cast<float>(maths::X87(end->x) - start->x),
                               .y = static_cast<float>(maths::X87(end->y) - start->y),
                               .z = static_cast<float>(maths::X87(end->z) - start->z),
                               .w = static_cast<float>(maths::X87(end->w) - start->w)};
    float hit_distance = 0.0F;
    if (render::ray_hits_triangle(*start, along, std::get<0>(triangle), std::get<1>(triangle), std::get<2>(triangle),
                                  &hit_distance)) {
        // (x through the unrounded product, the others rounded first)
        const maths::X87 x = maths::X87(along.x) * hit_distance;
        auto y = static_cast<float>(maths::X87(along.y) * hit_distance);
        auto z = static_cast<float>(maths::X87(along.z) * hit_distance);
        auto w = static_cast<float>(maths::X87(along.w) * hit_distance);
        out->z = static_cast<float>(maths::X87(z) + start->z);
        out->w = static_cast<float>(maths::X87(w) + start->w);
        out->x = static_cast<float>(x + start->x);
        out->y = static_cast<float>(maths::X87(y) + start->y);
        return true;
    }
    render::ProbeRay feeler;
    if (feeler.get_collision_along(start, end, false) == 0) {
        return false;
    }
    // (the face hit becomes the triangle tried first next time)
    render::HitMesh* object = feeler.hit().object;
    const render::TriMeshSource* geometry = object->geometry();
    const int face = static_cast<int>(feeler.hit().face);
    for (int corner = 0; corner < 3; ++corner) {
        const auto vertex = static_cast<int>(geometry->face_vertex(face, corner));
        core::at(triangle, corner) = vertex_position3(object, vertex);
    }
    *out = feeler.contact_pos();
    return true;
}

// NOT ORIGINAL (rounds VERTLAND, THPS4DRIFT) - a THPS4 script's jump (Obj_Jump ... lands_where_started), as THPS4's engine
// steps it (THPS4.exe 0x004A15C0, called at 0x004A1C41 after the frame's move): the jump's height is its own (+0x320,
// from Obj_Jump's place on), the object's meanwhile the move's. Under the height it began at, straight above that place
// it lands there; moved sideways since, the object - at the move's height - is put on the ground under it by its own
// stick-to-ground distances (0x004A8600: none found, or none set, and it stays), that is the new place and height, and
// the jump lands there when it is under it. The height lies in the object's afterwards (0x004A1C46).
void KinematicsModule::update_source_jump()
{
    // (0x004A15C3-0x004A1607: frame x frame x 0.5 x gravity + speed x frame + height, then the speed)
    const maths::X87 frame = step_seconds_;
    jump_.pos.y = static_cast<float>((frame * frame * 0.5 * jump_.gravity) + (maths::X87(jump_.speed) * frame) + jump_.pos.y);
    jump_.speed = static_cast<float>((maths::X87(jump_.gravity) * frame) + jump_.speed);
    const maths::Vec4& pos = entity()->at_point();
    if (jump_.pos.y < jump_.start.y) {
        if (jump_.start.x != pos.x || jump_.start.z != pos.z) {
            put_on_ground_at_once();
            jump_.start = pos;
        }
        if (jump_.pos.y < jump_.start.y) {
            jump_.pos.y = jump_.start.y;
            motion_flags_ &= ~kMotionJumping;
        }
    }
    jump_.pos = {.x = pos.x, .y = jump_.pos.y, .z = pos.z, .w = pos.w};
}

// 0x00424870
void KinematicsModule::update_jump()
{
    if (jump_.lands_where_started) {
        update_source_jump();
        return;
    }
    const maths::Vec4& pos = entity()->at_point();
    float x = pos.x;
    float z = pos.z;
    float w = pos.w;
    const maths::X87 fall = maths::X87(jump_.gravity) * step_seconds_;
    const maths::X87 rise = (maths::X87(jump_.speed) * step_seconds_) + (fall * step_seconds_ * 0.5);
    if (jump_.has_heading) {
        // (along the heading at the start's speed: x and z through rounded products, w through an unrounded one)
        const float frame = step_seconds_;
        const maths::X87 speed = jump_.start_speed;
        const maths::X87 along_w = speed * jump_.direction.w * frame;
        auto along_z = static_cast<float>(speed * jump_.direction.z);
        auto along_x = static_cast<float>(speed * jump_.direction.x);
        x = static_cast<float>((maths::X87(along_x) * frame) + x);
        z = static_cast<float>(maths::X87(z) + (maths::X87(along_z) * frame));
        w = static_cast<float>(maths::X87(w) + along_w);
    }
    auto y = static_cast<float>(maths::X87(pos.y) + rise);
    jump_.speed = static_cast<float>(fall + jump_.speed);
    if (rise < 0.0) {
        // (coming down: landed at land_height, or on whatever is below)
        if (jump_.has_land_height) {
            if (y < jump_.land_height) {
                motion_flags_ &= ~kMotionJumping;
                y = jump_.land_height;
            }
        } else {
            render::ProbeRay feeler;
            auto above = static_cast<float>(maths::X87(w) + 1.0F);
            feeler.line().start = {
                .x = x, .y = static_cast<float>(maths::X87(y) + jump_.col_above), .z = z, .w = above};
            feeler.line().end = {
                .x = x, .y = static_cast<float>(maths::X87(y) + -jump_.col_below), .z = z, .w = above};
            if (feeler.get_hit_shape(true, false) != 0) {
                motion_flags_ &= ~kMotionJumping;
            }
        }
    }
    jump_.pos = {.x = x, .y = y, .z = z, .w = w};
}

namespace {
bool g_stick_to_ground_at_once = false; // (NOT ORIGINAL - set_stick_to_ground_at_once)
} // namespace

void set_stick_to_ground_at_once(bool on) { g_stick_to_ground_at_once = on; }

// NOT ORIGINAL (round TWINTH22) - THPS4.exe's 0x004A8600 (set_stick_to_ground_at_once; a THPS4 jump's landing)
bool KinematicsModule::put_on_ground_at_once()
{
    if (ground_.above == 0.0F && ground_.below == 0.0F) {
        return false;
    }
    maths::Mat4& matrix = entity()->basis_frame();
    maths::Vec4& pos = entity()->at_point();
    // The right row, then the line's ends (x87 sums stored once), the object put at the ground's point
    const maths::Vec4& up = core::at(matrix.row, 1);
    const maths::Vec4& at = core::at(matrix.row, 2);
    core::at(matrix.row, 0) = {.x = static_cast<float>((maths::X87(up.y) * at.z) - (maths::X87(up.z) * at.y)),
                               .y = static_cast<float>((maths::X87(up.z) * at.x) - (maths::X87(up.x) * at.z)),
                               .z = static_cast<float>((maths::X87(up.x) * at.y) - (maths::X87(up.y) * at.x)),
                               .w = 0.0F};
    core::at(matrix.row, 0).make_unit();
    const auto w = static_cast<float>(maths::X87(pos.w) + 1.0F);
    const maths::Vec4 start = {
        .x = pos.x,
        .y = static_cast<float>((maths::x87fn::fabs(maths::X87(ground_.above)) * maths::kInchesPerFoot) + pos.y),
        .z = pos.z,
        .w = w};
    const maths::Vec4 end = {
        .x = pos.x,
        .y = static_cast<float>(-(maths::x87fn::fabs(maths::X87(ground_.below)) * maths::kInchesPerFoot) + pos.y),
        .z = pos.z,
        .w = w};
    maths::Vec4 hit;
    if (!get_ground_hit(ground_.triangle, &end, &start, &hit)) {
        return false;
    }
    // (THPS4 puts the whole point, its w the line's - pos.w + 1; the w kept here)
    pos.x = hit.x;
    pos.y = hit.y;
    pos.z = hit.z;
    ground_offset_ = 0.0F;
    return true;
}

// 0x00425F40
bool KinematicsModule::stick_to_ground()
{
    if (ground_.above == 0.0F && ground_.below == 0.0F) {
        return false;
    }
    if (g_stick_to_ground_at_once) {
        return put_on_ground_at_once();
    }
    maths::Mat4& matrix = entity()->basis_frame();
    maths::Vec4& pos = entity()->at_point();
    if (ground_.height_only) {
        // The right axis from up and at, then the ground under it: the height to make up (Update eases it in).
        const maths::Vec4& up = core::at(matrix.row, 1);
        const maths::Vec4& at = core::at(matrix.row, 2);
        auto right_x = static_cast<float>((maths::X87(at.z) * up.y) - (maths::X87(at.y) * up.z));
        auto right_y = static_cast<float>((maths::X87(up.z) * at.x) - (maths::X87(at.z) * up.x));
        auto right_z = static_cast<float>((maths::X87(at.y) * up.x) - (maths::X87(up.y) * at.x));
        core::at(matrix.row, 0) = {.x = right_x, .y = right_y, .z = right_z, .w = 0.0F};
        core::at(matrix.row, 0).make_unit();
        auto above = static_cast<float>(maths::x87fn::fabs(maths::X87(ground_.above)) * maths::kInchesPerFoot);
        const float below = -static_cast<float>(maths::x87fn::fabs(maths::X87(ground_.below)) * 12.0F);
        auto w = static_cast<float>(maths::X87(pos.w) + 1.0F);
        const maths::Vec4 start = {.x = pos.x, .y = static_cast<float>(maths::X87(above) + pos.y), .z = pos.z, .w = w};
        const maths::Vec4 end = {.x = pos.x, .y = static_cast<float>(maths::X87(below) + pos.y), .z = pos.z, .w = w};
        maths::Vec4 hit;
        if (!get_ground_hit(ground_.triangle, &end, &start, &hit)) {
            return false;
        }
        ground_offset_ = static_cast<float>(maths::X87(hit.y) - pos.y);
        return true;
    }

    // Three feelers - behind on the right, behind on the left, ahead in the middle (72 back or ahead, 30 to the
    // side): the ground's points give the height and the orientation.
    const render::ProbeRay feeler; // (made and never used)
    maths::Vec4& right = core::at(matrix.row, 0);
    maths::Vec4& up = core::at(matrix.row, 1);
    maths::Vec4& at = core::at(matrix.row, 2);
    up = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 1.0F};
    {
        auto z = static_cast<float>((maths::X87(up.x) * at.y) - (maths::X87(up.y) * at.x));
        auto y = static_cast<float>((maths::X87(up.z) * at.x) - (maths::X87(up.x) * at.z));
        auto x = static_cast<float>((maths::X87(at.z) * up.y) - (maths::X87(at.y) * up.z));
        right = {.x = x, .y = y, .z = z, .w = 0.0F};
        right.make_unit();
    }
    const std::array<float, 4> ahead = {
        {static_cast<float>(maths::X87(at.x) * 72.0F), static_cast<float>(maths::X87(at.y) * 72.0F),
         static_cast<float>(maths::X87(at.z) * 72.0F), static_cast<float>(maths::X87(at.w) * 72.0F)}};
    const std::array<float, 4> side = {{static_cast<float>(maths::X87(right.x) * 30.0F),
                                        static_cast<float>(maths::X87(right.y) * 30.0F),
                                        static_cast<float>(maths::X87(right.z) * 30.0F),
                                        static_cast<float>(maths::X87(right.w) * 30.0F)}};
    auto move = [&pos](const std::array<float, 4>& by, maths::X87 scale) {
        auto& position = pos;
        for (int i = 0; i < 4; ++i) {
            position[i] = static_cast<float>(maths::X87(position[i]) + (core::at(by, i) * scale));
        }
    };
    // (a feeler from DistAbove over the position to DistBelow under it, feet; the products unrounded)
    auto line = [&](maths::Vec4* start, maths::Vec4* end) {
        const float x = pos.x;
        const float y = pos.y;
        const float z = pos.z;
        const float w = pos.w;
        *start = {.x = x,
                  .y = static_cast<float>((maths::X87(ground_.above) * maths::kInchesPerFoot) + y),
                  .z = z,
                  .w = w};
        *end = {.x = x,
                .y = static_cast<float>(maths::X87(y) -
                                        (maths::X87(ground_.below) * maths::kInchesPerFoot)),
                .z = z,
                .w = w};
    };
    maths::Vec4 start;
    maths::Vec4 end;
    maths::Vec4 back_right;
    maths::Vec4 back_left;
    maths::Vec4 front;
    move(ahead, -1.0);
    move(side, 1.0);
    line(&start, &end);
    const bool hit_right = get_ground_hit(core::at(ground_.triangles, 0), &end, &start, &back_right);
    move(side, -kStepDistance);
    line(&start, &end);
    bool hit_left = false;
    if (get_ground_hit(core::at(ground_.triangles, 1), &end, &start, &back_left)) {
        hit_left = true;
        if (hit_right) {
            right = {.x = static_cast<float>(maths::X87(back_right.x) - back_left.x),
                     .y = static_cast<float>(maths::X87(back_right.y) - back_left.y),
                     .z = static_cast<float>(maths::X87(back_right.z) - back_left.z),
                     .w = static_cast<float>(maths::X87(back_right.w) - back_left.w)};
            right.make_unit();
        }
    }
    move(ahead, kStepDistance);
    move(side, 1.0);
    line(&start, &end);
    move(ahead, -1.0); // (back where it was)
    if (!get_ground_hit(core::at(ground_.triangles, 2), &end, &start, &front) || !hit_left || !hit_right) {
        return false;
    }
    // The height: half way between the back's middle and the front; at: towards the front from the back's
    // middle, half way from the old at; up: at x right.
    pos.y = static_cast<float>(maths::X87(back_left.y) + back_right.y);
    pos.y = static_cast<float>(maths::X87(pos.y) * kHalf);
    pos.y = static_cast<float>(maths::X87(front.y) + pos.y);
    pos.y = static_cast<float>(maths::X87(pos.y) * kHalf);
    maths::Vec4 back = back_right + back_left;
    back /= kTwo;
    back -= front;
    back *= -1.0F;
    back.make_unit();
    at += back;
    at /= kTwo;
    up = maths::cross_vec(at, right);
    up.make_unit();
    return true;
}

// 0x004269F0
bool KinematicsModule::move_to(script::Struct* params, script::Script* /*script*/, maths::Vec4 target, uint32_t node)
{
    move_.target = target;
    const maths::Vec4& pos = entity()->at_point();
    const maths::X87 dx = maths::X87(move_.target.x) - pos.x;
    const maths::X87 dy = maths::X87(move_.target.y) - pos.y;
    const maths::X87 dz = maths::X87(move_.target.z) - pos.z;
    move_.acceleration = 0.0F;
    move_.distance = static_cast<float>(maths::x87fn::sqrt(((dz * dz) + (dy * dy)) + (dx * dx)));
    move_start_ = pos;
    move_.done = 0.0F;
    move_.arrive_node = 0;
    motion_flags_ = (motion_flags_ & ~kMotionFollowingPath) | kMotionMoving;
    float time = target.x; // (the original reads `time` into the target's x argument)
    if (params->fetch_float(kTime, &time, 0)) {
        move_speed_ = static_cast<float>(maths::X87(move_.distance) / time);
        return false;
    }
    float speed = 0.0F;
    if (!params->fetch_float(kSpeed, &speed, 0)) {
        // (no speed or time: there at once)
        entity()->at_point() = move_.target;
        motion_flags_ &= ~kMotionMoving;
        if ((node != 0U) && params->has_bare_flag(kOrient)) {
            face_node(level_nodes::fetch_vertex(node, true));
        }
        return true;
    }
    int units = 2; // (miles per hour)
    if (params->has_bare_flag(kMph)) {
        units = 2;
    } else if (params->has_bare_flag(kFps)) {
        units = 1;
    } else if (params->has_bare_flag(kIps)) {
        units = 0;
    }
    params->fetch_float(kAcceleration, &move_.acceleration, 0);
    maths::X87 inches = speed; // (kept unrounded)
    if (units == 2) {
        inches = maths::mph_to_inches_per_second(inches);
        move_.acceleration = static_cast<float>(maths::mph_to_inches_per_second(move_.acceleration));
    } else if (units == 1) {
        inches = inches * maths::kInchesPerFoot;
        move_.acceleration = static_cast<float>(maths::X87(move_.acceleration) * maths::kInchesPerFoot);
    }
    if (move_.acceleration == 0.0F) {
        move_speed_ = static_cast<float>(inches);
        return false;
    }
    move_.max_speed = static_cast<float>(inches);
    move_speed_ = 0.0F;
    return false;
}

// 0x00426C10
void KinematicsModule::glide_to_node(script::Struct* params, script::Script* script)
{
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 0);
    if (name == 0U) {
        return;
    }
    if (!level_nodes::node_exists(name)) {
        // NOT ORIGINAL (round T1BEDROOM) - the original moves the object to (0, 0, 0) and reads the missing node's
        // structure through the null on arrival (arrive_at_node: a crash): a logged script error and no move instead
        // (script_errors.h). THUG2's SkateshopAI places the skater at its main menu's trg_playerrestart - in THUG1's CAS
        // room, which hasn't one, the game crashed.
        const uint32_t object = entity() != nullptr ? entity()->ident() : 0U;
        script::report_script_error(script != nullptr ? script->script_title() : 0U, name,
                                    text::format("Obj_MoveToNode on %s: no node %s in the level",
                                                 script::name_text(object).c_str(), script::name_text(name).c_str()));
        return;
    }
    maths::Vec4 pos;
    level_nodes::fetch_place(name, &pos);
    if (move_to(params, script, pos, name)) {
        arrive_at_node(name);
    } else {
        move_.arrive_node = name;
    }
}

// 0x00426CB0
void KinematicsModule::move_to_position(script::Struct* params, script::Script* script, bool absolute)
{
    maths::Vec4 pos = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    params->fetch_vec(0U, &pos, 0);
    if (params->has_bare_flag(kMaxCoords)) {
        pos.negate_x_rotate_x90();
    }
    if (!absolute) {
        const maths::Vec4& at = entity()->at_point();
        pos = {.x = pos.x + at.x, .y = pos.y + at.y, .z = pos.z + at.z, .w = pos.w + at.w};
    }
    move_to(params, script, pos, 0);
}

// 0x00426D80
void KinematicsModule::move_to_link(script::Struct* params, script::Script* script)
{
    int link = 0;
    const int links = static_cast<int>(level_nodes::get_link_count(list_link_));
    if (links == 0) {
        return;
    }
    if (params->fetch_int_value(kLinkNum, &link, 0)) {
        link -= 1;
    } else if (links > 1 && params->has_bare_flag(kRandomLink)) {
        link = maths::rnd(links);
    }
    script::Struct* node = level_nodes::fetch_neighbour_node(list_link_, link);
    const uint32_t name = level_nodes::get_node_name(node);
    maths::Vec4 pos;
    level_nodes::fetch_place(node, &pos);
    if (move_to(params, script, pos, 0)) {
        arrive_at_node(name);
    } else {
        move_.arrive_node = name;
    }
}

// The body of Obj_MoveForward / obj_move_left: `dist` along the matrix row (x, y, z through rounded products, w
// through an unrounded one).
void KinematicsModule::move_along(script::Struct* params, script::Script* script, const maths::Vec4& direction)
{
    float distance = 0.0F;
    params->fetch_float(kDist, &distance, 0);
    const maths::Vec4& pos = entity()->at_point();
    const maths::X87 w = maths::X87(distance) * direction.w;
    auto z = static_cast<float>(maths::X87(distance) * direction.z);
    auto y = static_cast<float>(maths::X87(distance) * direction.y);
    auto x = static_cast<float>(maths::X87(distance) * direction.x);
    const maths::Vec4 target = {.x = static_cast<float>(maths::X87(x) + pos.x),
                                .y = static_cast<float>(maths::X87(y) + pos.y),
                                .z = static_cast<float>(maths::X87(z) + pos.z), .w = static_cast<float>(w + pos.w)};
    move_to(params, script, target, 0);
}

// --- script member functions ---

// 0x004268C0
bool KinematicsModule::obj_stick_to_ground(script::Struct* params, script::Script* /*script*/)
{
    params->fetch_float(kDistAbove, &ground_.above, 0);
    params->fetch_float(kDistBelow, &ground_.below, 0);
    if (params->has_bare_flag(kOff)) {
        motion_flags2_ &= ~kMotion2StickToGround;
        return true;
    }
    motion_flags2_ |= kMotion2StickToGround;
    if (ground_.above == 0.0F && ground_.below == 0.0F) {
        return false;
    }
    stick_to_ground();
    return true;
}

// 0x00426960
bool KinematicsModule::obj_skip_to_restart(script::Struct* params, script::Script* /*script*/)
{
    uint32_t name = 0;
    params->read_hash_value(0U, &name, 0);
    script::Struct* node = level_nodes::fetch_vertex(name, true);
    maths::Vec4 pos;
    level_nodes::fetch_place(node, &pos);
    entity()->at_point() = pos;
    face_node(node);
    // (its model brought up to date: a crash without a model component)
    ObjectModule* model = entity()->fetch_module(kModel);
    model->tick_frame();
    return true;
}

// 0x004272D0
bool KinematicsModule::obj_move_to_pos_stored(script::Struct* params, script::Script* script)
{
    move_to(params, script, stored_.pos, 0);
    return true;
}

// 0x00427320
bool KinematicsModule::obj_move_forward(script::Struct* params, script::Script* script)
{
    move_along(params, script, core::at(entity()->basis_frame().row, 2));
    return true;
}

// 0x004273D0
bool KinematicsModule::obj_move_left(script::Struct* params, script::Script* script)
{
    move_along(params, script, core::at(entity()->basis_frame().row, 0));
    return true;
}

// 0x00427470
bool KinematicsModule::obj_move_to_pos(script::Struct* params, script::Script* script)
{
    move_to_position(params, script, true);
    return true;
}

// 0x00427490
bool KinematicsModule::obj_move_to_rel_pos(script::Struct* params, script::Script* script)
{
    move_to_position(params, script, false);
    return true;
}

// 0x004274B0
bool KinematicsModule::obj_move_to_link(script::Struct* params, script::Script* script)
{
    move_to_link(params, script);
    return true;
}

} // namespace objects

