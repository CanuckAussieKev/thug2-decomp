// Quaternions (base/maths/quat_rotation.h) and the vector rotations made with them. From the disassembly of 0x00420140-0x0042023E,
// 0x00420A50-0x00420B4A, 0x00421440-0x00421484, 0x0042E1F0 and 0x0042E310. The x87 roundings are kept: values the
// original stores are rounded to float, the ones it keeps on the FPU stack are worked in double.

#include "base/maths/x87.h"
#include "base/maths/quat_rotation.h"

#include <array>
#include <cmath>

#include "base/maths/mat4.h"
#include "base/core/checked_index.h"

namespace maths {

namespace {
constexpr maths::X87 kHalfAngleScale = 0.5; // the quaternion's components are half-angle values

// The matrix's element at row `r`, column `c`.
maths::X87 get_at(const Mat4& matrix, int row_index, int column) { return core::at(matrix.row, row_index)[column]; }

} // namespace

// 0x00420AC0
QuatRotation* QuatRotation::init_from_axis_angle(const Vec4& axis, float angle)
{
    const maths::X87 ax = axis.x;
    const maths::X87 ay = axis.y;
    const maths::X87 az = axis.z;
    auto length = static_cast<float>(maths::x87fn::sqrt((ax * ax) + (ay * ay) + (az * az)));
    const maths::X87 half = maths::X87(angle) * 0.5;
    const maths::X87 inverse = length > 0.0F ? 1.0 / length : 0.0;
    auto sin_half = static_cast<float>(maths::x87fn::sin(half) * inverse);
    z = sin_half * axis.z;
    y = sin_half * axis.y;
    x = sin_half * axis.x;
    w = static_cast<float>(maths::x87fn::cos(half));
    return this;
}

// 0x00420140
QuatRotation& QuatRotation::operator*=(const QuatRotation& other)
{
    const maths::X87 ax = x;
    const maths::X87 ay = y;
    const maths::X87 az = z;
    const maths::X87 aw = w;
    const maths::X87 bx = other.x;
    const maths::X87 by = other.y;
    const maths::X87 bz = other.z;
    const maths::X87 bw = other.w;
    const maths::X87 cross0 = (bz * ay) - (by * az);
    auto cross1 = static_cast<float>((az * bx) - (bz * ax));
    auto cross2 = static_cast<float>((by * ax) - (bx * ay));
    auto sum0 = static_cast<float>(maths::X87(static_cast<float>(bx * aw)) + (ax * bw));
    const float sum1 = static_cast<float>(by * aw) + static_cast<float>(ay * bw);
    const float sum2 = static_cast<float>(bz * aw) + static_cast<float>(az * bw);
    x = static_cast<float>(cross0 + sum0);
    y = sum1 + cross1;
    z = sum2 + cross2;
    w = static_cast<float>((bw * aw) - (((bz * az) + (by * ay)) + (bx * ax)));
    return *this;
}

// 0x00420B50
Vec4* QuatRotation::spin_by(Vec4* out, const Vec4& v) const
{
    const QuatRotation conjugate = {.x = -x, .y = -y, .z = -z, .w = w};
    const QuatRotation point = {.x = v.x, .y = v.y, .z = v.z, .w = 1.0F};
    QuatRotation result = *this;
    result *= point;
    result *= conjugate;
    *out = {.x = result.x, .y = result.y, .z = result.z, .w = result.w};
    return out;
}

// 0x00420A50
Vec4& Vec4::rotate_about_x(float angle)
{
    const maths::X87 sine = maths::x87fn::sin(maths::X87(angle));
    const maths::X87 cosine = maths::x87fn::cos(maths::X87(angle));
    const maths::X87 old_y = y;
    y = static_cast<float>((cosine * y) - (sine * z));
    z = static_cast<float>((cosine * z) + (old_y * sine));
    return *this;
}

// 0x00420A90
Vec4& Vec4::rotate_about_y(float angle)
{
    if (vector_sums() == VectorSums::kXyz) { // (NOT ORIGINAL, round TWIN15: THUG.exe 0x0042F6D0's - turn_about_y)
        turn_about_y(*this, angle);
        return *this;
    }
    const maths::X87 sine = maths::x87fn::sin(maths::X87(angle));
    const maths::X87 cosine = maths::x87fn::cos(maths::X87(angle));
    const maths::X87 old_x = x;
    x = static_cast<float>((sine * z) + (cosine * x));
    z = static_cast<float>(-(old_x * sine) + (cosine * z));
    return *this;
}

// 0x00421440
Vec4& Vec4::rotate_about_axis(const Vec4& axis, float angle)
{
    QuatRotation rotation{};
    rotation.init_from_axis_angle(axis, angle);
    Vec4 turned{};
    *this = *rotation.spin_by(&turned, *this);
    return *this;
}

// 0x0042E1F0 (the x87 sums in double; the first branch's 0.5 / s is stored as a float, the second's isn't)
QuatRotation* QuatRotation::from_matrix(const Mat4& matrix)
{
    const maths::X87 trace = (get_at(matrix, 1, 1) + get_at(matrix, 0, 0)) + get_at(matrix, 2, 2);
    if (trace > 0.0) {
        const maths::X87 root = maths::x87fn::sqrt(trace + 1.0);
        w = static_cast<float>(kHalfAngleScale * root);
        const auto factor = static_cast<float>(0.5 / root);
        x = static_cast<float>((get_at(matrix, 2, 1) - get_at(matrix, 1, 2)) * factor);
        y = static_cast<float>((get_at(matrix, 0, 2) - get_at(matrix, 2, 0)) * factor);
        z = static_cast<float>((get_at(matrix, 1, 0) - get_at(matrix, 0, 1)) * factor);
        return this;
    }
    // From the largest diagonal element.
    int largest = get_at(matrix, 1, 1) > get_at(matrix, 0, 0) ? 1 : 0;
    if (get_at(matrix, 2, 2) > get_at(matrix, largest, largest)) {
        largest = 2;
    }
    const int next = (largest + 1) % 3;
    const int after_next = (next + 1) % 3;
    const maths::X87 root = maths::x87fn::sqrt(
        (get_at(matrix, largest, largest) - (get_at(matrix, after_next, after_next) + get_at(matrix, next, next))) +
        1.0);
    const std::array<float*, 3> components = {{&x, &y, &z}};
    *core::at(components, largest) = static_cast<float>(kHalfAngleScale * root);
    const maths::X87 factor = 0.5 / root;
    *core::at(components, next) =
        static_cast<float>((get_at(matrix, next, largest) + get_at(matrix, largest, next)) * factor);
    *core::at(components, after_next) =
        static_cast<float>((get_at(matrix, after_next, largest) + get_at(matrix, largest, after_next)) * factor);
    w = static_cast<float>((get_at(matrix, after_next, next) - get_at(matrix, next, after_next)) * factor);
    return this;
}

// 0x0042E310
QuatRotation* QuatRotation::make_unit(float length)
{
    const maths::X87 current =
        maths::x87fn::sqrt((((maths::X87(x) * x) + (maths::X87(y) * y)) + (maths::X87(z) * z)) +
                  (maths::X87(w) * w));
    if (!(current > 0.0)) {
        return this;
    }
    const maths::X87 scale = length / current;
    x = static_cast<float>(scale * x);
    y = static_cast<float>(scale * y);
    z = static_cast<float>(scale * z);
    w = static_cast<float>(scale * w);
    return this;
}

} // namespace maths
