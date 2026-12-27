#pragma once

#include "base/maths/vec4.h"

namespace objects {
class GameEntity;
} // namespace objects

// NOT ORIGINAL (round TWINTH27; from car_contact.cpp, round T3CARS) - THPS3's moving objects' test of a skater against
// their box: THPS3.exe 0x0048AB90, the test its vehicles (0x00484C00) and its bouncy objects (0x004843D0) make of each
// skater - one rule for both (CarContactModule, BouncyObjectModule).
//
// Skipped when the skater is farther than twice the sum of the two radii (his THPS3 box's 39.155, the object's half box
// diagonal): the distance (z z + y y) + x x of object - skater, as 0x0040E410 sums it. Else the segment along the
// skater's up axis from his box's bottom (-40.694) to its top (34.103) around a point 6 units from him towards the
// object (horizontally) and 36 up, in the object's own space (its rotation rows), against the box (its faces included).
// THPS3 adds the two objects' +0x330 to the point's height (the skater's less the object's - a field neither the
// moving objects' constructors nor the bouncy object's set): left out, as before.
namespace objects::thps3_box {

// THPS3's skater's radius (THPS3.exe 0x004B5070: +0x8C).
inline constexpr float kSkaterRadius = 39.155F;

// 0x004FB390's radius of a box: half its diagonal - sqrt((dz dz + dy dy) + dx dx) x 0.5, d = min - max.
[[nodiscard]] float radius_of(const maths::Vec4& low, const maths::Vec4& high);

// 0x0048AB90: whether `skater` meets `object`'s box (low..high in its own space; `radius` its radius).
[[nodiscard]] bool skater_meets(const GameEntity* object, const maths::Vec4& low, const maths::Vec4& high, float radius,
                                const GameEntity* skater);

} // namespace objects::thps3_box
