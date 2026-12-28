// NOT ORIGINAL (round TWINTH27) - THPS3's moving objects' box test of a skater: see thps3_box_test.h. From THPS3.exe's
// 0x0048AB90 and 0x004FB390 (car_contact.cpp's, round T3CARS, made one for every THPS3 object that meets the skater).

#include "game/world/thps3_box_test.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/objects/entity.h"

namespace objects::thps3_box {

namespace {

// THPS3's skater's box (THPS3.exe 0x004B5070: +0x6C / +0x5C) - the up axis's ends.
constexpr float kSkaterBoxBottom = -40.6938F;
constexpr float kSkaterBoxTop = 34.1031F;
// 0x0048AB90's point: 6 units towards the object (0x0058E0FC), 36 up (0x0058E10C).
constexpr float kTowards = 6.0F;
constexpr float kRaise = 36.0F;

float dot3(const maths::Vec4& a, const maths::Vec4& b) { return (a.x * b.x) + (a.y * b.y) + (a.z * b.z); }

// The segment from `a` to `b` meets the box (both ends and the box in the same space; the box's faces included).
bool segment_meets_box(const maths::Vec4& a, const maths::Vec4& b, const maths::Vec4& low, const maths::Vec4& high)
{
    float enter = 0.0F;
    float leave = 1.0F;
    for (int axis = 0; axis < 3; ++axis) {
        const float from = a[axis];
        const float step = b[axis] - from;
        if (step == 0.0F) {
            if (from < low[axis] || from > high[axis]) {
                return false;
            }
            continue;
        }
        float t0 = (low[axis] - from) / step;
        float t1 = (high[axis] - from) / step;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        enter = std::max(enter, t0);
        leave = std::min(leave, t1);
        if (enter > leave) {
            return false;
        }
    }
    return true;
}

} // namespace

float radius_of(const maths::Vec4& low, const maths::Vec4& high)
{
    // (0x004FB3C8-0x004FB41E: min - max, then (z z + y y) + x x)
    const float dx = low.x - high.x;
    const float dy = low.y - high.y;
    const float dz = low.z - high.z;
    return std::sqrt(((dz * dz) + (dy * dy)) + (dx * dx)) * 0.5F;
}

bool skater_meets(const GameEntity* object, const maths::Vec4& low, const maths::Vec4& high, float radius,
                  const GameEntity* skater)
{
    const maths::Vec4& pos = object->at_point();
    // (0x0048ABA7-0x0048ABDE: object - skater, (z z + y y) + x x, its root against (skater's + object's) x 2)
    const maths::Vec4& him = skater->at_point();
    const maths::Vec4 apart{.x = pos.x - him.x, .y = pos.y - him.y, .z = pos.z - him.z, .w = 0.0F};
    const float distance = std::sqrt(((apart.z * apart.z) + (apart.y * apart.y)) + (apart.x * apart.x));
    if (!((kSkaterRadius + radius) + (kSkaterRadius + radius) >= distance)) {
        return false;
    }
    // The point: 6 towards the object (horizontally), 36 up; the segment along the skater's up axis.
    maths::Vec4 offset = him;
    offset -= pos;
    maths::Vec4 towards{.x = -offset.x, .y = 0.0F, .z = -offset.z, .w = 0.0F};
    const float across = std::sqrt(dot3(towards, towards));
    if (across > 0.0F) {
        towards *= kTowards / across;
    }
    maths::Vec4 centre = offset;
    centre += towards;
    centre.y += kRaise;
    const maths::Vec4& up = skater->basis_frame().row[1];
    maths::Vec4 bottom = up;
    bottom *= kSkaterBoxBottom;
    bottom += centre;
    maths::Vec4 top = up;
    top *= kSkaterBoxTop;
    top += centre;
    // In the object's own space (its rotation rows: right, up, at).
    const maths::Mat4& frame = object->basis_frame();
    const auto local = [&frame](const maths::Vec4& v) {
        return maths::Vec4{
            .x = dot3(v, frame.row[0]), .y = dot3(v, frame.row[1]), .z = dot3(v, frame.row[2]), .w = 1.0F};
    };
    return segment_meets_box(local(bottom), local(top), low, high);
}

} // namespace objects::thps3_box
