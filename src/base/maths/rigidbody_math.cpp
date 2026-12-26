// Two maths helpers the rigid body's code sits next to: Vec4::set_length (vec4.h) and QuatRotation::fetch_mat (quat_rotation.h).
// set_length's x87 work is maths::X87 (rounded by the precision in force); fetch_mat's is at 53 bits: what the original
// keeps on the FPU stack is a double here, what it stores a float.

#include <cmath>
#include <span>

#include "base/maths/mat4.h"
#include "base/maths/quat_rotation.h"
#include "base/maths/vec4.h"
#include "base/core/checked_index.h"
namespace maths {

namespace {

double get_wide(float value) { return value; }
float get_narrow(double value) { return static_cast<float>(value); }

} // namespace

// 0x0042BBF0
Vec4* Vec4::set_length(float length)
{
    if (vector_sums() == VectorSums::kXyz) {
        // (NOT ORIGINAL, round TWIN15 - THUG.exe 0x00434480: the squared length summed x, y, z, its root and the scale
        // each stored as a float, at the precision in force; x, y, z times the scale, each stored)
        const auto squared = static_cast<float>(((maths::X87(x) * x) + (maths::X87(y) * y)) + (maths::X87(z) * z));
        const auto current = static_cast<float>(maths::x87fn::sqrt(maths::X87(squared)));
        if (!(current > 0.0F)) {
            return this;
        }
        const auto scale = static_cast<float>(maths::X87(length) / current);
        x = static_cast<float>(maths::X87(x) * scale);
        y = static_cast<float>(maths::X87(scale) * y);
        z = static_cast<float>(maths::X87(scale) * z);
        return this;
    }
    // x87 code kept in registers (0x0042BBF8-0x0042BC08: x x + y y, + z z, FSQRT; 0x0042BC1F FDIVR; 0x0042BC23-0x0042BC34
    // the scale times x, y, z, each stored): each operation rounded by the precision in force - at the game thread's
    // 24 bits a float's (round TWINTH15; it was worked in plain doubles, up to a float step off THUG2.exe's in every
    // mode - the same code as THPS3.exe's 0x004A1E80 and THPS4.exe's 0x004BB1A0).
    const maths::X87 current = maths::x87fn::sqrt(((maths::X87(x) * x) + (maths::X87(y) * y)) + (maths::X87(z) * z));
    if (!(current > 0.0)) {
        return this;
    }
    const maths::X87 scale = maths::X87(length) / current;
    x = static_cast<float>(scale * x);
    y = static_cast<float>(scale * y);
    z = static_cast<float>(scale * z);
    return this;
}

// 0x0042BC40: with s = 2 / |q|^2 - x * s kept unrounded, y * s and z * s rounded; the products by x unrounded, the
// others rounded (as the original keeps them).
Mat4* QuatRotation::fetch_mat(Mat4* out) const
{
    const double length_sqr = (((get_wide(x) * x) + (get_wide(y) * y)) + (get_wide(z) * z)) + (get_wide(w) * w);
    const double scale = length_sqr > 0.0 ? 2.0 / length_sqr : 0.0;
    const double xs = scale * x;
    const float ys = get_narrow(scale * y);
    const float zs = get_narrow(scale * z);
    const float wx = get_narrow(xs * w);
    const float wy = get_narrow(get_wide(ys) * w);
    const float wz = get_narrow(get_wide(zs) * w);
    const double xx = xs * x;
    const double xy = get_wide(ys) * x;
    const double xz = get_wide(zs) * x;
    const float yy = get_narrow(get_wide(ys) * y);
    const float yz = get_narrow(get_wide(zs) * y);
    const double zz = get_wide(zs) * z;

    const std::span<float, 16> elements = out->floats();
    core::at(elements, 0) = get_narrow(1.0 - (yy + zz));
    core::at(elements, 4) = get_narrow(xy + wz);
    core::at(elements, kMatZx) = get_narrow(xz - wy);
    core::at(elements, 1) = get_narrow(xy - wz);
    core::at(elements, kMatYy) = get_narrow(1.0 - (zz + xx));
    core::at(elements, kMatZy) = get_narrow(get_wide(yz) + wx);
    core::at(elements, 2) = get_narrow(xz + wy);
    core::at(elements, kMatYz) = get_narrow(get_wide(yz) - wx);
    core::at(elements, kMatZz) = get_narrow(1.0 - (get_wide(yy) + xx));
    return out;
}

} // namespace maths
