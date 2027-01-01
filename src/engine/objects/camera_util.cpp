// The cameras' shared helpers: see camera_util.h. From the disassembly of 0x004E4340-0x004E4857.

#include "base/maths/x87.h"
#include "engine/objects/camera_util.h"

#include <cmath>

#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "base/core/checked_index.h"
#include "engine/render/coll_obj.h"

namespace objects {

namespace {

// The collision feeler (render::ProbeRay): its line, the hit's fraction of it and point; what it hit held by a smart
// pointer (let go of by its destructor).
class Feeler {
public:
    Feeler() = default;
    ~Feeler() = default;
    Feeler(const Feeler&) = delete;
    Feeler& operator=(const Feeler&) = delete;
    // 0x004170F0: faces with any of `skip` (or without all of `need`) are passed through.
    void set_excluded(render::FaceFlag skip, render::FaceFlag need)
    {
        as_feeler()->set_excluded({.ignore = skip, .require = need});
    }
    // 0x004171D0
    void change_strand(const maths::Vec4& start, const maths::Vec4& end) { as_feeler()->change_strand(&start, &end); }
    // 0x004172F0
    bool get_hit_shape(int a, int b) { return as_feeler()->get_hit_shape(a != 0, b != 0) != 0; }
    // 0x00417710: the line set, then get_hit_shape.
    bool get_hit_shape(const maths::Vec4& start, const maths::Vec4& end, int a)
    {
        return as_feeler()->get_collision_along(&start, &end, a != 0) != 0;
    }
    [[nodiscard]] const maths::Vec4& kickoff() const { return ray_.line().start; }
    [[nodiscard]] const maths::Vec4& get_end() const { return ray_.line().end; }
    [[nodiscard]] float get_fraction() const { return ray_.reach(); }
    [[nodiscard]] const maths::Vec4& get_point() const { return ray_.contact_pos(); }

private:
    render::ProbeRay* as_feeler() { return &ray_; }
    render::ProbeRay ray_;
};

// 0x0042BBF0: x, y and z scaled to `length` (left alone at length 0).
void set_length(maths::Vec4& v, float length) { v.set_length(length); }

// 0x00402550's maths (each component in double precision; w 0).
maths::Vec4 perpendicular(const maths::Vec4& a, const maths::Vec4& b)
{
    maths::Vec4 out{};
    out.x = static_cast<float>((maths::X87(a.y) * b.z) - (maths::X87(a.z) * b.y));
    out.y = static_cast<float>((maths::X87(a.z) * b.x) - (maths::X87(a.x) * b.z));
    out.z = static_cast<float>((maths::X87(a.x) * b.y) - (maths::X87(a.y) * b.x));
    out.w = 0.0F;
    return out;
}

constexpr float kMinimumDistance = 13.899999618530273F; // 0x0064B2CC
constexpr float kSideProbe = 8.0F;

} // namespace

// 0x004E4340
maths::X87 frame_blend(float rate, float seconds)
{
    const maths::X87 scaled = maths::X87(seconds) * 60.0F * rate;
    return scaled / ((1.0F - maths::X87(rate)) + scaled);
}

maths::Vec4 pulled_short_of_hit(const maths::Vec4& position, const maths::Vec4& focus, float distance, float fraction)
{
    constexpr float kShortOfHit = 0.9F; // (0x0058ADEC)
    constexpr float kNearest = 11.9F;   // (0x0058B0EC)
    maths::X87 share = fraction;
    if (share * distance * kShortOfHit < kNearest) {
        share = maths::X87(kNearest) / (maths::X87(distance) * kShortOfHit);
    }
    share *= kShortOfHit;
    const auto along = [&share](float to, float from) { return from + static_cast<float>(maths::X87(to - from) * share); };
    return {.x = along(position.x, focus.x),
            .y = along(position.y, focus.y),
            .z = along(position.z, focus.z),
            .w = along(position.w, focus.w)};
}

// 0x004E4360
void avoid_camera_collisions(maths::Vec4* position, maths::Mat4* matrix, const maths::Vec4* target,
                             const maths::Vec4* focus, bool sideways, bool refocus)
{
    maths::Vec4& pos = *position;
    // The direction from the target, normalised (z unrounded until then); w's difference as it is.
    const float dw = pos.w - target->w;
    const maths::X87 dz = maths::X87(pos.z) - target->z;
    const float dy = pos.y - target->y;
    const float dx = pos.x - target->x;
    float dir_x = dx;
    float dir_y = dy;
    auto dir_z = static_cast<float>(dz);
    const maths::X87 length = maths::x87fn::sqrt(((maths::X87(dx) * dx) + (maths::X87(dy) * dy)) + (dz * dz));
    if (length > 0.0) {
        const maths::X87 inverse = 1.0 / length;
        dir_x = static_cast<float>(dx * inverse);
        dir_y = static_cast<float>(dy * inverse);
        dir_z = static_cast<float>(dz * inverse);
    }
    Feeler feeler;
    feeler.set_excluded(render::kCameraIgnoredFaceFlags, render::kNoFaceFlags);
    // From the target to 2 beyond the camera.
    maths::Vec4 beyond{};
    beyond.x = (dir_x + dir_x) + pos.x;
    beyond.y = (dir_y + dir_y) + pos.y;
    beyond.z = (dir_z + dir_z) + pos.z;
    beyond.w = static_cast<float>(maths::X87(dw) + dw + pos.w);
    feeler.change_strand(*target, beyond);
    if (feeler.get_hit_shape(1, 0)) {
        const maths::Vec4& start = feeler.kickoff();
        const maths::Vec4& end = feeler.get_end();
        const maths::X87 lx = maths::X87(end.x) - start.x;
        const maths::X87 ly = maths::X87(end.y) - start.y;
        const maths::X87 lz = maths::X87(end.z) - start.z;
        auto line_length = static_cast<float>(maths::x87fn::sqrt(((lx * lx) + (ly * ly)) + (lz * lz)));
        maths::X87 fraction = feeler.get_fraction();
        if (fraction * line_length < kMinimumDistance) {
            fraction = maths::X87(kMinimumDistance) / line_length;
        }
        const maths::X87 pull = (fraction * line_length) - 2.0F;
        auto pw = static_cast<float>(dw * pull);
        auto pz = static_cast<float>(dir_z * pull);
        auto py = static_cast<float>(dir_y * pull);
        auto px = static_cast<float>(pull * dir_x);
        pos.x = px + target->x;
        pos.y = py + target->y;
        pos.z = pz + target->z;
        pos.w = pw + target->w;
    }
    if (!sideways) {
        return;
    }
    // Off a wall 8 to the right, else to the left.
    const maths::Vec4& right = core::at(matrix->row, 0);
    maths::Vec4 probe = {.x = right.x, .y = 0.0F, .z = right.z, .w = 0.0F};
    set_length(probe, kSideProbe);
    probe.x += pos.x;
    probe.y += pos.y;
    probe.z += pos.z;
    probe.w += pos.w;
    bool hit = feeler.get_hit_shape(pos, probe, 1);
    if (hit) {
        const maths::Vec4& point = feeler.get_point();
        probe.x -= point.x;
        probe.y -= point.y;
        probe.z -= point.z;
        probe.w -= point.w;
        pos.x -= probe.x;
        pos.y -= probe.y;
        pos.z -= probe.z;
        pos.w -= probe.w;
    } else {
        probe = {.x = -right.x, .y = 0.0F, .z = -right.z, .w = 0.0F};
        set_length(probe, kSideProbe);
        probe.x += pos.x;
        probe.y += pos.y;
        probe.z += pos.z;
        probe.w += pos.w;
        hit = feeler.get_hit_shape(pos, probe, 1);
        if (hit) {
            const maths::Vec4& point = feeler.get_point();
            const maths::X87 ox = maths::X87(probe.x) - point.x;
            const maths::X87 oy = maths::X87(probe.y) - point.y;
            const float oz = probe.z - point.z;
            const float ow = probe.w - point.w;
            pos.x = static_cast<float>(pos.x - ox);
            pos.y = static_cast<float>(pos.y - oy);
            pos.z -= oz;
            pos.w -= ow;
        }
    }
    if (!refocus || !hit) {
        return;
    }
    // Look from the new position at the focus.
    maths::Vec4& at = core::at(matrix->row, 2);
    maths::Vec4& up = core::at(matrix->row, 1);
    maths::Vec4& across = core::at(matrix->row, 0);
    at = {.x = focus->x - pos.x, .y = focus->y - pos.y, .z = focus->z - pos.z, .w = 1.0F};
    at.make_unit();
    across = perpendicular(up, at);
    across.make_unit();
    up = perpendicular(at, across);
    up.make_unit();
    across = {.x = -across.x, .y = -across.y, .z = -across.z, .w = -across.w};
    at = {.x = -at.x, .y = -at.y, .z = -at.z, .w = -at.w};
    across.w = 0.0F;
    up.w = 0.0F;
    at.w = 0.0F;
    core::at(matrix->row, 3).w = 1.0F;
}

} // namespace objects
