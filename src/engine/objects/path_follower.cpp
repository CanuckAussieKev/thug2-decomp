// Following a path of linked nodes (0x00469B00-0x0046AA9F). See path_follower.h.
//
// The original keeps many intermediate values on the x87 stack between instructions; where it does, they're kept
// in double here (and rounded to float where it stores them), in the original's order of operations.

#include "base/maths/x87.h"
#include "engine/objects/path_follower.h"

#include <cmath>
#include <cstdint>

#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/objects/motion.h"
#include "engine/objects/entity.h"
#include "engine/script/nodes.h"
#include "base/maths/random.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"

namespace objects {

namespace {
constexpr maths::X87 kHalf = 0.5;
constexpr float kHalfF = 0.5F;

constexpr uint32_t kPathComponent = 0x0A015E17; // the owner's component that picks links and hears of nodes

ObjectModule* path_component(GameEntity* owner) { return owner->fetch_module(kPathComponent); }
// The component's choice: a random link (true) or the first (not rewritten yet).
bool picks_random_link(ObjectModule* component)
{
    return core::down_cast<KinematicsModule>(component)->picks_random_link();
}
// The component told that `node` has been passed (not rewritten yet).
void node_passed(ObjectModule* component, uint32_t node)
{
    core::down_cast<KinematicsModule>(component)->arrive_at_node(node);
}
// x, y and z scaled to `length` (0x0042BBF0, not rewritten yet).
void set_length(maths::Vec4& v, float length) { v.set_length(length); }
// D3DXMatrixMultiply (linked library code).
void d3dx_multiply(maths::Mat4& out, const maths::Mat4& a, const maths::Mat4& b)
{
    maths::matrix_multiply(&out, &a, &b);
}

// NOT ORIGINAL (round TWIN17) - THUG.exe's path follower (0x0050FAB0-0x00510C33) sums every inline squared length
// and dot product x, y, z (its spans 0x00510400 / 0x005101A0 / 0x00510520 / 0x00510690 / 0x0050FAB0, its distance
// along the heading 0x005107C4), where THUG2's sums z, y, x (or x, z, y). maths::VectorSums::kXyz (a ported THUG1
// career, kVectorSumsXyz) selects THUG.exe's order; THUG2's own is unchanged.
bool sums_xyz() { return maths::vector_sums() == maths::VectorSums::kXyz; }
maths::X87 sum_xyz(maths::X87 x, maths::X87 y, maths::X87 z) { return (x + y) + z; }

// NOT ORIGINAL (round TWINTH16) - THPS4.exe's path follower: set_path_lengths_by_helper / set_path_radius_short_first
// (path_follower.h).
bool g_lengths_by_helper = false;
bool g_radius_short_first = false;
// NOT ORIGINAL (round TWINTH28) - THPS3.exe's path follower: set_path_step_divides (path_follower.h).
bool g_step_divides = false;
bool g_corner_carry = false; // (not original - set_path_corner_carry, round TWINTH28)
// A length THPS4.exe measures with its squared length 0x00403940 (x, y, z) where THUG2 sums inline.
bool helper_sums_xyz() { return sums_xyz() || g_lengths_by_helper; }

// The length of a - b, unrounded: (z, y, then x) squared and summed (THUG.exe: x, y, z; THPS4.exe too where it
// measures it with its helper - `by_helper`).
maths::X87 span_to(const maths::Vec4& a, const maths::Vec4& b, bool by_helper = false)
{
    const maths::X87 x = maths::X87(a.x) - b.x;
    const maths::X87 y = maths::X87(a.y) - b.y;
    const maths::X87 z = maths::X87(a.z) - b.z;
    if (sums_xyz() || (by_helper && g_lengths_by_helper)) {
        return maths::x87fn::sqrt(sum_xyz(x * x, y * y, z * z));
    }
    return maths::x87fn::sqrt((z * z) + (y * y) + (x * x));
}
// THPS4.exe's corner test 0x004AB930: the distance left to the node, a - b, summed z, x, then y (0x004AB9F7-0x004ABA05).
maths::X87 span_to_zxy(const maths::Vec4& a, const maths::Vec4& b)
{
    const maths::X87 x = maths::X87(a.x) - b.x;
    const maths::X87 y = maths::X87(a.y) - b.y;
    const maths::X87 z = maths::X87(a.z) - b.z;
    return maths::x87fn::sqrt((z * z) + (x * x) + (y * y));
}
// A vector's length, unrounded (0x004023C0's maths: x, y, then z).
maths::X87 len_of(const maths::Vec4& v)
{
    return maths::x87fn::sqrt((maths::X87(v.x) * v.x) + (maths::X87(v.y) * v.y) +
                     (maths::X87(v.z) * v.z));
}
// 0x00402530's maths, unrounded (z, y, then x; THUG.exe: x, y, z - its 0x00402110 and its inline dot at 0x005107C4).
maths::X87 get_dot(const maths::Vec4& a, const maths::Vec4& b)
{
    if (sums_xyz()) {
        return sum_xyz(maths::X87(a.x) * b.x, maths::X87(a.y) * b.y, maths::X87(a.z) * b.z);
    }
    return (maths::X87(a.z) * b.z) + (maths::X87(a.y) * b.y) + (maths::X87(a.x) * b.x);
}

} // namespace

void set_path_lengths_by_helper(bool on) { g_lengths_by_helper = on; }
bool path_lengths_by_helper() { return g_lengths_by_helper; }
void set_path_radius_short_first(bool on) { g_radius_short_first = on; }
void set_path_step_divides(bool on) { g_step_divides = on; }
void set_path_corner_carry(bool on) { g_corner_carry = on; }

// 0x0046A1D0
PathFollower::PathFollower(GameEntity* owner) : owner_(owner)
{
    core::at(tick_.row, 0) = {.x = 1.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(tick_.row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 0.0F};
    core::at(tick_.row, 2) = {.x = 0.0F, .y = 0.0F, .z = 1.0F, .w = 0.0F};
    core::at(tick_.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    segment_origin_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    unknown84_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    end_point_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
}

// 0x00469B00
void PathFollower::read_node_position()
{
    level_nodes::fetch_place(level_nodes::fetch_vertex(list_link_, true), &end_point_);
    if (level_nodes::get_link_count(list_link_) == 0) {
        flag_bits_ |= kFlagLastNode;
    } else {
        flag_bits_ &= ~kFlagLastNode;
    }
}

// 0x0046A120
bool PathFollower::get_next_node()
{
    const uint32_t links = level_nodes::get_link_count(list_link_);
    if (links == 0) {
        return false;
    }
    last_node_ = list_link_;
    if (picks_random_link(path_component(owner_))) {
        list_link_ = level_nodes::fetch_link(list_link_, maths::rnd(static_cast<int>(links)));
    } else {
        list_link_ = level_nodes::fetch_link(list_link_, 0);
    }
    segment_origin_ = end_point_;
    read_node_position();
    return true;
}

// 0x00469F60
void PathFollower::refresh_placement()
{
    at_point_ = segment_origin_;
    const maths::X87 dx = maths::X87(end_point_.x) - segment_origin_.x;
    const maths::X87 dy = maths::X87(end_point_.y) - segment_origin_.y;
    const float dz = end_point_.z - segment_origin_.z;
    const float dw = end_point_.w - segment_origin_.w;
    auto fraction = static_cast<float>(maths::X87(along_) / byte_count_);
    auto sx = static_cast<float>(dx * fraction);
    const maths::X87 sy = dy * fraction;
    const maths::X87 sz = maths::X87(dz) * fraction;
    auto sw = static_cast<float>(maths::X87(dw) * fraction);
    at_point_.x = static_cast<float>(maths::X87(sx) + at_point_.x);
    at_point_.y = static_cast<float>(sy + at_point_.y);
    at_point_.z = static_cast<float>(sz + at_point_.z);
    at_point_.w = static_cast<float>(maths::X87(sw) + at_point_.w);
}

// 0x0046A000
bool PathFollower::check_corner()
{
    if (corner_distance_ != 0.0F) {
        if (level_nodes::get_link_count(list_link_) == 0) {
            return false;
        }
        maths::Vec4 next;
        level_nodes::fetch_place(level_nodes::fetch_neighbour_node(list_link_, 0), &next);
        const maths::X87 between = span_to(next, end_point_);
        if (between < corner_distance_) {
            const maths::X87 cut = between * 0.5;
            cut_ = static_cast<float>(cut);
            auto left = static_cast<float>(g_lengths_by_helper && !sums_xyz() ? span_to_zxy(end_point_, at_point_)
                                                                              : span_to(end_point_, at_point_));
            if (cut > left) {
                cut_ = left;
            }
            flag_bits_ |= kFlagCorner;
            return true;
        }
    }
    flag_bits_ &= ~kFlagCorner;
    cut_ = corner_distance_;
    return true;
}

// 0x0046A250
bool PathFollower::start_segment(bool by_helper)
{
    const maths::X87 along = span_to(at_point_, segment_origin_, by_helper);
    along_ = static_cast<float>(along);
    byte_count_ = static_cast<float>(span_to(segment_origin_, end_point_, by_helper));
    along_ = static_cast<float>(along + carry_);
    carry_ = 0.0F;
    maths::Vec4& heading = core::at(tick_.row, 2);
    heading = {.x = end_point_.x - segment_origin_.x, .y = end_point_.y - segment_origin_.y, .z = end_point_.z - segment_origin_.z,
               .w = end_point_.w - segment_origin_.w};
    heading.make_unit();
    check_corner();
    return true;
}

// 0x00469B80
int PathFollower::compute_arc()
{
    // the corner point: as far along the next segment from the node as the position is short of it
    const maths::X87 dx = maths::X87(at_point_.x) - segment_origin_.x;
    const maths::X87 dy = maths::X87(at_point_.y) - segment_origin_.y;
    const maths::X87 dz = maths::X87(at_point_.z) - segment_origin_.z;
    bend_point_ = segment_origin_;
    // (THUG.exe 0x0050FAB0 sums each of this function's squared lengths x, y, z - see sums_xyz; THPS4.exe 0x004AB450
    // too, by its helper 0x00403940 - 0x004AB4EF, 0x004AB56E, 0x004AB65E, 0x004AB6CF)
    const bool thug1 = sums_xyz();
    const bool xyz = helper_sums_xyz();
    auto short_of = static_cast<float>(
        maths::x87fn::sqrt(xyz ? sum_xyz(dx * dx, dy * dy, dz * dz) : (dz * dz) + (dy * dy) + (dx * dx)));
    const maths::X87 ex = maths::X87(end_point_.x) - segment_origin_.x;
    const maths::X87 ey = maths::X87(end_point_.y) - segment_origin_.y;
    const float ez = end_point_.z - segment_origin_.z;
    const float ew = end_point_.w - segment_origin_.w;
    const maths::X87 segment = maths::x87fn::sqrt(xyz ? sum_xyz(ex * ex, ey * ey, maths::X87(ez) * ez)
                                                      : (ex * ex) + (maths::X87(ez) * ez) + (ey * ey));
    const maths::X87 scale = short_of / segment;
    auto scalef = static_cast<float>(scale);
    auto cx = static_cast<float>(ex * scale);
    const maths::X87 cy = ey * scalef;
    const maths::X87 cz = maths::X87(ez) * scalef;
    auto cw = static_cast<float>(maths::X87(ew) * scalef);
    bend_point_.x = static_cast<float>(maths::X87(cx) + bend_point_.x);
    bend_point_.y = static_cast<float>(cy + bend_point_.y);
    bend_point_.z = static_cast<float>(cz + bend_point_.z);
    bend_point_.w = static_cast<float>(maths::X87(cw) + bend_point_.w);
    if ((flag_bits_ & kFlagCorner) != 0U) {
        return 0;
    }
    if (short_of == 0.0F) {
        return 2;
    }

    // the arc's centre: on the bisector, through the middle of position - corner
    auto mx = static_cast<float>((maths::X87(bend_point_.x) - at_point_.x) * kHalf);
    const maths::X87 my = (maths::X87(bend_point_.y) - at_point_.y) * 0.5;
    const maths::X87 mz = maths::X87(bend_point_.z - at_point_.z) * 0.5;
    auto mw = static_cast<float>(maths::X87(bend_point_.w - at_point_.w) * kHalf);
    auto half_chord = static_cast<float>(maths::x87fn::sqrt(
        xyz ? sum_xyz(maths::X87(mx) * mx, my * my, mz * mz) : (maths::X87(mx) * mx) + (mz * mz) + (my * my)));
    auto mid_x = static_cast<float>(maths::X87(mx) + at_point_.x);
    auto mid_y = static_cast<float>(my + at_point_.y);
    const maths::X87 mid_z = mz + at_point_.z;
    const maths::X87 mid_w = maths::X87(mw) + at_point_.w;
    auto qx = static_cast<float>(maths::X87(mid_x) - segment_origin_.x);
    auto qy = static_cast<float>(maths::X87(mid_y) - segment_origin_.y);
    auto qz = static_cast<float>(mid_z - segment_origin_.z);
    const maths::X87 qw = mid_w - segment_origin_.w;
    const maths::X87 bisector = maths::x87fn::sqrt(
        xyz ? sum_xyz(maths::X87(qx) * qx, maths::X87(qy) * qy, maths::X87(qz) * qz)
            : (maths::X87(qz) * qz) + (maths::X87(qy) * qy) + (maths::X87(qx) * qx));
    auto bisectorf = static_cast<float>(bisector);
    const bool tight = 6.0 * bisector < half_chord;
    if (tight || bisector == 0.0) {
        return 0;
    }
    // (THUG.exe 0x0050FD88-0x0050FDA6: the half chord times the short-of first, stored, then over the bisector)
    // (THPS4.exe 0x004AB718-0x004AB71C: (short of / bisector) x the half chord - set_path_radius_short_first)
    const maths::X87 radius = thug1 ? maths::X87(static_cast<float>(maths::X87(half_chord) * short_of)) / bisectorf
                              : g_radius_short_first ? maths::X87(short_of) / bisector * half_chord
                                                     : maths::X87(half_chord) / bisector * short_of;
    radius_ = static_cast<float>(radius);
    if (radius == 0.0) {
        return 2;
    }
    center_.w = static_cast<float>(qw);
    auto to_center = static_cast<float>(maths::X87(short_of) * short_of / bisectorf);
    center_.x = qx;
    center_.y = qy;
    center_.z = qz;
    set_length(center_, to_center);
    center_ += segment_origin_;

    // the frame: from the centre to the position, its axis, and the heading
    maths::Vec4& out = core::at(tick_.row, 0);
    maths::Vec4& axis = core::at(tick_.row, 1);
    maths::Vec4& heading = core::at(tick_.row, 2);
    out = center_ - at_point_;
    heading = center_ - bend_point_;
    if (len_of(out) == 0.0 || len_of(heading) == 0.0) {
        return 2;
    }
    out.make_unit();
    heading.make_unit();
    const maths::X87 angle = maths::x87fn::acos(get_dot(out, heading));
    arc_angle_ = static_cast<float>(angle);
    // (THUG.exe 0x0050FEBF-0x0050FEDD: the angle stored as a float before it is multiplied by the radius)
    arc_length_ = static_cast<float>((thug1 ? maths::X87(arc_angle_) : angle) * radius_);
    axis = maths::cross_vec(out, heading);
    if (len_of(axis) == 0.0) {
        return 2;
    }
    axis.make_unit();
    heading = maths::cross_vec(out, axis);
    if (len_of(heading) == 0.0) {
        return 2;
    }
    heading.make_unit();
    along_ = carry_;
    carry_ = 0.0F;
    return 1;
}

// 0x0046A320
void PathFollower::arc_step(float distance)
{
    const maths::X87 step = maths::X87(distance) / arc_length_ * arc_angle_;
    step_ = static_cast<float>(step);
    maths::Mat4 turn;
    d3dx_multiply(tick_, maths::make_yaw_matrix(turn, static_cast<float>(step)), tick_);
    if (core::at(tick_.row, 1).y > 0.0F) {
        step_ = step_ * -1.0F;
    }
    const maths::X87 out = -maths::X87(radius_);
    const maths::Vec4& from_center = core::at(tick_.row, 0);
    at_point_.z = static_cast<float>(out * from_center.z);
    at_point_.w = static_cast<float>(out * from_center.w);
    at_point_.x = static_cast<float>(out * from_center.x);
    at_point_.y = static_cast<float>(out * from_center.y);
    at_point_.x = at_point_.x + center_.x;
    at_point_.y = center_.y + at_point_.y;
    at_point_.z = center_.z + at_point_.z;
    at_point_.w = center_.w + at_point_.w;
}

// 0x0046A550
void PathFollower::start_corner()
{
    switch (compute_arc()) {
    case 0:
        // no arc: blend into the next segment from here
        center_ = at_point_;
        along_ = carry_;
        cur_phase_ = PathFollower::Phase::kBlend;
        byte_count_ = static_cast<float>(span_to(at_point_, segment_origin_));
        break;
    case 1:
        cur_phase_ = PathFollower::Phase::kArc;
        break;
    case 2: {
        const uint32_t passed = last_node_;
        node_passed(path_component(owner_), passed);
        along_ = byte_count_ - along_;
        flag_bits_ &= ~kFlagTellNode;
        start_segment();
        refresh_placement();
        cur_phase_ = PathFollower::Phase::kStraight;
        break;
    }
    default:
        break;
    }
}

// 0x0046A3F0
void PathFollower::kickoff(uint32_t node, const maths::Vec4* position)
{
    cur_phase_ = PathFollower::Phase::kStart;
    flag_bits_ = 0;
    carry_ = 0.0F;
    along_ = 0.0F;
    list_link_ = node;
    segment_origin_ = *position;
    at_point_ = segment_origin_;
    read_node_position();
    while (span_to(at_point_, end_point_) < 1.0) {
        if (!get_next_node()) {
            return;
        }
    }
    maths::Vec4& heading = core::at(tick_.row, 2);
    heading = {.x = end_point_.x - at_point_.x, .y = end_point_.y - at_point_.y, .z = end_point_.z - at_point_.z,
               .w = end_point_.w - at_point_.w};
    heading.make_unit();
}

namespace {
PathFollower::TickObserver g_tick_observer = nullptr; // (not original: round TWIN17)
} // namespace

void PathFollower::set_tick_observer(TickObserver observer) { g_tick_observer = observer; }

// 0x0046A640
bool PathFollower::tick_frame(float distance, const maths::Vec4* direction)
{
    if (g_tick_observer == nullptr) {
        return tick_frame_steps(distance, direction);
    }
    // (not original: round TWIN17 - the twin's pf= note)
    const int phase_before = static_cast<int>(cur_phase_);
    const float along_before = along_;
    const bool done = tick_frame_steps(distance, direction);
    g_tick_observer({.owner = owner_,
                     .phase_before = phase_before,
                     .along_before = along_before,
                     .distance = distance,
                     .direction = direction,
                     .phase_after = static_cast<int>(cur_phase_),
                     .along = along_,
                     .length = byte_count_,
                     .at = &at_point_,
                     .heading = &core::at(tick_.row, 2)});
    return done;
}

bool PathFollower::tick_frame_steps(float distance, const maths::Vec4* direction)
{
    if (cur_phase_ == PathFollower::Phase::kDone) {
        return true;
    }
    if (direction) {
        const maths::X87 along = get_dot(core::at(tick_.row, 2), *direction);
        if (g_step_divides) {
            // (not original - set_path_step_divides: THPS3.exe 0x00493EC2-0x00493EF6, the distance over the dot; its
            // fcom / test ah 0x40 takes an unordered dot as zero too)
            distance = (along == 0.0 || std::isnan(along.value())) ? 1.0F
                                                                                : static_cast<float>(distance / along);
        } else {
            distance = along == 0.0 ? 1.0F : static_cast<float>(along * distance);
        }
    }
    switch (cur_phase_) {
    case PathFollower::Phase::kStart:
        start_segment();
        step_ = 0.0F;
        cur_phase_ = PathFollower::Phase::kStraight;
        [[fallthrough]];
    case PathFollower::Phase::kStraight: {
        const maths::X87 along = maths::X87(distance) + along_;
        along_ = static_cast<float>(along);
        if ((flag_bits_ & kFlagLastNode) != 0U) {
            if (!(along >= byte_count_)) { // (unordered too, as the original's comparisons below)
                refresh_placement();
                return false;
            }
            last_node_ = list_link_;
            segment_origin_ = end_point_;
            at_point_ = segment_origin_;
            cur_phase_ = PathFollower::Phase::kDone;
            return true;
        }
        if (!(along >= maths::X87(byte_count_) - cut_)) {
            refresh_placement();
            return false;
        }
        if (cut_ == 0.0F) {
            at_point_ = end_point_;
            node_passed(path_component(owner_), list_link_);
            if (get_next_node()) {
                cur_phase_ = PathFollower::Phase::kStart;
                return false;
            }
            return true; // (the state isn't set to done)
        }
        refresh_placement();
        get_next_node();
        flag_bits_ |= kFlagTellNode;
        start_corner();
        return false;
    }
    case PathFollower::Phase::kArc: {
        const maths::X87 along = maths::X87(distance) + along_;
        along_ = static_cast<float>(along);
        if (((flag_bits_ & kFlagTellNode) != 0U) && along >= maths::X87(arc_length_) * kHalf) {
            const uint32_t passed = last_node_;
            flag_bits_ &= ~kFlagTellNode;
            node_passed(path_component(owner_), passed);
        }
        if (!(along_ > arc_length_)) {
            arc_step(distance);
            return false;
        }
        const maths::X87 over = maths::X87(along_) - arc_length_;
        carry_ = static_cast<float>(over);
        arc_step(static_cast<float>(maths::X87(distance) - over));
        if (!g_corner_carry) {
            carry_ = 0.0F; // (not original - set_path_corner_carry: THPS3.exe keeps it for 0x00493220, 0x004940C4-0x004940DC)
        }
        start_segment();
        refresh_placement();
        step_ = 0.0F;
        cur_phase_ = PathFollower::Phase::kStraight;
        return false;
    }
    case PathFollower::Phase::kBlend: {
        const maths::X87 along = maths::X87(distance) + along_;
        along_ = static_cast<float>(along);
        auto fraction = static_cast<float>(along / byte_count_);
        maths::Vec4 offset;
        if (along < byte_count_) {
            at_point_ = center_;
            offset = segment_origin_ - center_;
            offset *= fraction;
        } else {
            at_point_ = segment_origin_;
            offset = bend_point_ - segment_origin_;
            offset *= static_cast<float>(maths::X87(fraction) - 1.0);
        }
        at_point_ += offset;
        const maths::Vec4 into = segment_origin_ - center_;
        const maths::Vec4 next = bend_point_ - segment_origin_;
        float blend = fraction * kHalfF;
        if (blend >= kHalfF && ((flag_bits_ & kFlagTellNode) != 0U)) {
            const uint32_t passed = last_node_;
            flag_bits_ &= ~kFlagTellNode;
            node_passed(path_component(owner_), passed);
        }
        if (blend >= 1.0F) {
            blend = 1.0F;
            // (not original - set_path_corner_carry: THPS3.exe 0x00494389-0x004943A7 carries the blend's overshoot, along less
            // twice the length, into the next segment)
            carry_ = g_corner_carry ? static_cast<float>(maths::X87(along_) - (maths::X87(byte_count_) + byte_count_))
                                    : 0.0F;
            start_segment(false); // (THPS4.exe: its function 0x004AB330, THUG2's sums)
            cur_phase_ = PathFollower::Phase::kStraight;
        }
        maths::Vec4& heading = core::at(tick_.row, 2);
        heading = into * static_cast<float>(1.0 - blend);
        heading += next * blend;
        heading.make_unit();
        return false;
    }
    case PathFollower::Phase::kDone:
        break;
    }
    return false;
}

// 0x0046A1B0
void PathFollower::get_heading(maths::Vec4* out) { *out = core::at(tick_.row, 2); }

} // namespace objects
