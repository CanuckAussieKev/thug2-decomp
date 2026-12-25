#include "base/maths/x87.h"
#include "base/maths/vec4.h"

#include <cmath>
#include <gsl/assert>
#include <new>

#include "base/core/dbg.h"
#include "base/maths/maths.h"

namespace maths {
namespace {
constexpr maths::X87 kShortestDirection = 0.5;           // a vector shorter than this has no direction to compare
constexpr maths::X87 kDegreesPerRadian = 57.2957763671875; // the float at 0x00645468
// (not original: round TWIN15) THUG.exe's degrees per radian, the double at 0x0062D630
constexpr double kXyzDegreesPerRadian = 57.29577791868205;
VectorSums g_vector_sums = VectorSums::kThug2; // (not original: round TWIN15)

// (round TWIN15) THUG.exe 0x00403820's unit vector: the squared length summed x, y, z, its root and 1 / it each
// stored as a float; x, y, z times that, each stored (left alone at length 0). Numerically make_unit's.
void unit_xyz(Vec4& v)
{
    const auto squared =
        static_cast<float>(((maths::X87(v.x) * v.x) + (maths::X87(v.y) * v.y)) + (maths::X87(v.z) * v.z));
    const auto length = static_cast<float>(maths::x87fn::sqrt(maths::X87(squared)));
    if (length > 0.0F) {
        const auto scale = static_cast<float>(1.0 / maths::X87(length));
        v.x = static_cast<float>(maths::X87(v.x) * scale);
        v.y = static_cast<float>(maths::X87(v.y) * scale);
        v.z = static_cast<float>(maths::X87(v.z) * scale);
    }
}
} // namespace

void set_vector_sums(VectorSums order) { g_vector_sums = order; }
VectorSums vector_sums() { return g_vector_sums; }
namespace {
bool g_align_dot_yzx = false; // (set_align_dot_yzx)
} // namespace
void set_align_dot_yzx(bool on) { g_align_dot_yzx = on; }

// 0x00402310 - the component at `index` (0 x, 1 y, 2 z, 3 w). Not original: an index outside 0-3 ends the game with
// a report (the original read the memory after the vector).
float& Vec4::operator[](int index)
{
    Expects(index >= 0 && index < 4);
    switch (index) {
    case 0:
        return x;
    case 1:
        return y;
    case 2:
        return z;
    default:
        return w;
    }
}
float Vec4::operator[](int index) const
{
    Expects(index >= 0 && index < 4);
    switch (index) {
    case 0:
        return x;
    case 1:
        return y;
    case 2:
        return z;
    default:
        return w;
    }
}

// 0x00402340
Vec4& Vec4::operator+=(const Vec4& other)
{
    x += other.x;
    y += other.y;
    z += other.z;
    w += other.w;
    return *this;
}

// 0x00406050
Vec4& Vec4::operator-=(const Vec4& other)
{
    x -= other.x;
    y -= other.y;
    z -= other.z;
    w -= other.w;
    return *this;
}

// 0x00406080
Vec4& Vec4::flatten_onto_plane(const Vec4& normal)
{
    if (g_vector_sums == VectorSums::kXyz) {
        // (NOT ORIGINAL, round TWIN15 - THUG.exe 0x00405AD0: the dot summed x, y, z and stored as a float, each part
        // along the normal stored, then taken off; all products taken before writing, as below)
        const auto dot = static_cast<float>(((maths::X87(normal.x) * x) + (maths::X87(normal.y) * y)) +
                                            (maths::X87(normal.z) * z));
        const auto along_x = static_cast<float>(maths::X87(normal.x) * dot);
        const auto along_y = static_cast<float>(maths::X87(dot) * normal.y);
        const auto along_z = static_cast<float>(maths::X87(dot) * normal.z);
        const auto along_w = static_cast<float>(maths::X87(dot) * normal.w);
        x = static_cast<float>(maths::X87(x) - along_x);
        y = static_cast<float>(maths::X87(y) - along_y);
        z = static_cast<float>(maths::X87(z) - along_z);
        w = static_cast<float>(maths::X87(w) - along_w);
        return *this;
    }
    // All products are taken before writing, so this also works when `normal` is this vector. As the original's x87
    // code: the dot product and x's part along the normal stay in double; the other parts are rounded to floats
    // first, each difference rounded once more.
    const maths::X87 dot = ((maths::X87(normal.x) * x) + (maths::X87(z) * normal.z)) +
                       (maths::X87(y) * normal.y);
    const maths::X87 along_x = dot * normal.x;
    auto along_y = static_cast<float>(dot * normal.y);
    auto along_z = static_cast<float>(dot * normal.z);
    auto along_w = static_cast<float>(dot * normal.w);
    x = static_cast<float>(x - along_x);
    y = static_cast<float>(maths::X87(y) - along_y);
    z = static_cast<float>(maths::X87(z) - along_z);
    w = static_cast<float>(maths::X87(w) - along_w);
    return *this;
}

// 0x004060F0
// (The original relies on flatten_onto_plane leaving EDX alone; with both rewritten that no longer matters.)
Vec4& Vec4::align_to_plane(const Vec4& normal)
{
    const float length = len_of();
    if (g_align_dot_yzx) {
        // (NOT ORIGINAL, round TWINTH13 - THPS4.exe 0x004050D0: the dot summed y, z, x and stored, the normal times it
        // taken off, w too)
        const auto dot = static_cast<float>(((maths::X87(normal.y) * y) + (maths::X87(normal.z) * z)) +
                                            (maths::X87(normal.x) * x));
        const maths::Vec4 along = {.x = static_cast<float>(maths::X87(dot) * normal.x),
                                   .y = static_cast<float>(maths::X87(dot) * normal.y),
                                   .z = static_cast<float>(maths::X87(dot) * normal.z),
                                   .w = static_cast<float>(maths::X87(dot) * normal.w)};
        x = static_cast<float>(maths::X87(x) - along.x);
        y = static_cast<float>(maths::X87(y) - along.y);
        z = static_cast<float>(maths::X87(z) - along.z);
        w = static_cast<float>(maths::X87(w) - along.w);
    } else {
        flatten_onto_plane(normal);
    }
    if (len_of() == 0.0F) {
        x = -normal.z;
        y = normal.x;
        z = -normal.y;
    }
    make_unit();
    x *= length;
    y *= length;
    z *= length;
    w = 0.0F;
    return *this;
}

// 0x004061A0
Vec4& Vec4::change_heading(const Vec4& direction)
{
    // (NOT ORIGINAL, round TWIN15: VectorSums::kXyz - THUG.exe 0x00405C10 sums the squares x, y, z, the sum and its
    // root each stored as a float)
    const float length =
        g_vector_sums == VectorSums::kXyz
            ? static_cast<float>(maths::x87fn::sqrt(maths::X87(static_cast<float>(
                  ((maths::X87(x) * x) + (maths::X87(y) * y)) + (maths::X87(z) * z)))))
            : maths::x87fn::sqrt((z * z) + (y * y) + (x * x));
    *this = {.x = length * direction.x, .y = length * direction.y, .z = length * direction.z, .w = length * direction.w};
    return *this;
}

// 0x00406200
Vec4& Vec4::project_onto(const Vec4& axis)
{
    // As the original's x87 code: the dot product stays in double, each component rounded once. (NOT ORIGINAL, round
    // TWIN15: VectorSums::kXyz - THUG.exe 0x00405CA0 sums it x, y, z and stores it as a float.)
    const maths::X87 dot =
        g_vector_sums == VectorSums::kXyz
            ? maths::X87(static_cast<float>(((maths::X87(axis.x) * x) + (maths::X87(axis.y) * y)) +
                                            (maths::X87(axis.z) * z)))
            : ((maths::X87(axis.x) * x) + (maths::X87(z) * axis.z)) + (maths::X87(y) * axis.y);
    *this = {.x = static_cast<float>(dot * axis.x), .y = static_cast<float>(dot * axis.y), .z = static_cast<float>(dot * axis.z),
             .w = static_cast<float>(dot * axis.w)};
    return *this;
}

// 0x00405FA0
void Vec4::echo_out() const { debug::printf("[%f %f %f %f]\n", x, y, z, w); }

// 0x00406260
float Vec4::dominant_axis_index(int* axis) const
{
    int index = 0;
    if (maths::x87fn::fabs(y) <= maths::x87fn::fabs(x)) {
        index = maths::x87fn::fabs(x) < maths::x87fn::fabs(z) ? 2 : 0;
    } else {
        index = maths::x87fn::fabs(y) < maths::x87fn::fabs(z) ? 2 : 1;
    }
    if (axis) {
        *axis = index;
    }
    return (*this)[index];
}

// 0x00402370
Vec4& Vec4::operator*=(float scale)
{
    x *= scale;
    y *= scale;
    z *= scale;
    w *= scale;
    return *this;
}

// 0x004023A0
float Vec4::magnitude_squared() const { return (x * x) + (y * y) + (z * z); }

// 0x004023C0
float Vec4::len_of() const { return maths::x87fn::sqrt(magnitude_squared()); }

// 0x004023F0
Vec4& Vec4::make_unit()
{
    // As the original's x87 code: the length and its inverse stay in double precision; each component is rounded
    // once.
    const maths::X87 length =
        maths::x87fn::sqrt(((maths::X87(x) * x) + (maths::X87(y) * y)) + (maths::X87(z) * z));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        x = static_cast<float>(x * scale);
        y = static_cast<float>(y * scale);
        z = static_cast<float>(z * scale);
    }
    return *this;
}

// 0x00405EB0
Vec4& Vec4::turn_quarter_about_y(int quarter_turns)
{
    const float old_x = x;
    switch (quarter_turns) {
    case 1:
        x = z;
        z = -old_x;
        break;
    case 2:
        x = -x;
        z = -z;
        break;
    case 3:
        x = -z;
        z = old_x;
        break;
    default:
        break;
    }
    return *this;
}

// 0x00405EF0
void Vec4::degree_to_radian_conv()
{
    constexpr float kScale = 0.0174532925F; // pi / 180
    x *= kScale;
    y *= kScale;
    z *= kScale;
}

// 0x00405F20
void Vec4::convert_to_degrees()
{
    constexpr float kScale = 57.2957763671875F; // 180 / pi as the exe stores it (0x00645468: 0x42652EE0, one below
                                                // the nearest float, 57.2957795f)
    x *= kScale;
    y *= kScale;
    z *= kScale;
}

// 0x00405F50
void Vec4::feet_as_inches()
{
    x *= kInchesPerFoot;
    y *= kInchesPerFoot;
    z *= kInchesPerFoot;
}

// 0x00405F80
void Vec4::negate_x_rotate_x90()
{
    const float prev_y = y;
    x = -x;
    y = -z;
    z = prev_y;
}

// 0x00402440
Vec4 operator+(const Vec4& a, const Vec4& b) { return {.x = a.x + b.x, .y = a.y + b.y, .z = a.z + b.z, .w = a.w + b.w}; }

// 0x00402470
Vec4 operator-(const Vec4& a, const Vec4& b) { return {.x = a.x - b.x, .y = a.y - b.y, .z = a.z - b.z, .w = a.w - b.w}; }

// 0x004024A0
Vec4 operator*(const Vec4& v, float scale) { return {.x = v.x * scale, .y = v.y * scale, .z = v.z * scale, .w = v.w * scale}; }

// 0x004024D0
Vec4 operator*(float scale, const Vec4& v) { return v * scale; }

// 0x00402500
Vec4 operator-(const Vec4& v) { return {.x = -v.x, .y = -v.y, .z = -v.z, .w = -v.w}; }

// 0x00402530
float dot_vec(const Vec4& a, const Vec4& b) { return (a.x * b.x) + (a.y * b.y) + (a.z * b.z); }

// 0x00402550 (each difference of products rounded once, as the original's x87 code does)
Vec4 cross_vec(const Vec4& a, const Vec4& b)
{
    auto term = [](float left_a, float left_b, float right_a, float right_b) {
        return static_cast<float>((maths::X87(left_a) * left_b) - (maths::X87(right_a) * right_b));
    };
    return {.x = term(a.y, b.z, a.z, b.y), .y = term(a.z, b.x, a.x, b.z), .z = term(a.x, b.y, a.y, b.x), .w = 0.0F};
}

// 0x00402600
Seg::Seg(const Vec4& from, const Vec4& to) : start(from), end(to) {}

// 0x004A86D0
bool Vec4::operator!=(const Vec4& other) const { return other.x != x || other.y != y || other.z != z || other.w != w; }

// 0x0040AED0 (all four components exactly; NaN is unequal)
bool Vec4::operator==(const Vec4& other) const { return x == other.x && y == other.y && z == other.z && w == other.w; }

// 0x0040AF20 (x87: the reciprocal rounded to a float for x, y, z; w is multiplied by the unrounded one)
Vec4 operator/(const Vec4& v, float divisor)
{
    const maths::X87 inverse = 1.0 / maths::X87(divisor);
    auto rounded = static_cast<float>(inverse);
    return {.x = rounded * v.x, .y = rounded * v.y, .z = rounded * v.z, .w = static_cast<float>(inverse * v.w)};
}

// 0x00423650
Vec4& Vec4::operator/=(float divisor)
{
    const maths::X87 inverse = 1.0 / maths::X87(divisor);
    x = static_cast<float>(inverse * x);
    y = static_cast<float>(inverse * y);
    z = static_cast<float>(inverse * z);
    w = static_cast<float>(inverse * w);
    return *this;
}

// 0x00423680
maths::X87 get_distance(const Vec4& a, const Vec4& b)
{
    const maths::X87 dx = maths::X87(a.x) - b.x;
    const maths::X87 dy = maths::X87(a.y) - b.y;
    const maths::X87 dz = maths::X87(a.z) - b.z;
    return maths::x87fn::sqrt(((dz * dz) + (dx * dx)) + (dy * dy));
}

// 0x00406560
bool is_angle_beyond(const Vec4& a, const Vec4& b, float degrees)
{
    const maths::X87 length_a = maths::x87fn::sqrt(((maths::X87(a.x) * a.x) + (maths::X87(a.y) * a.y)) +
                                      (maths::X87(a.z) * a.z));
    if (length_a < kShortestDirection) {
        return false;
    }
    maths::X87 cosine =
        (((maths::X87(a.x) * b.x) + (maths::X87(b.z) * a.z)) + (maths::X87(a.y) * b.y)) /
        length_a;
    const maths::X87 length_b = maths::x87fn::sqrt(((maths::X87(b.y) * b.y) + (maths::X87(b.z) * b.z)) +
                                      (maths::X87(b.x) * b.x));
    if (length_b < kShortestDirection) {
        return false;
    }
    cosine /= length_b;
    const maths::X87 limit = maths::x87fn::cos(maths::X87(degrees) * 0.01745329238474369); // (the float at 0x00645464)
    if (!(cosine >= 0.0) && limit >= 0.0) { // (more than 90 degrees apart, a limit of 90 or less)
        return true;
    }
    return cosine < limit;
}

namespace {
// The cosine as the originals take it: rounded to a float, limited to [-1, 1] (NaN passes through).
maths::X87 clamped_cosine(maths::X87 dot)
{
    auto cosine = static_cast<float>(dot);
    if (cosine > 1.0F) {
        cosine = 1.0F;
    } else if (cosine < -1.0F) {
        cosine = -1.0F;
    }
    return cosine;
}
} // namespace

void turn_about_y(Vec4& v, maths::X87 angle)
{
    maths::X87 sine = maths::x87fn::sin(angle);
    maths::X87 cosine = maths::x87fn::cos(angle);
    if (g_vector_sums == VectorSums::kXyz) {
        const maths::X87 argument = static_cast<float>(angle);
        cosine = static_cast<float>(maths::x87fn::cos(argument));
        sine = static_cast<float>(maths::x87fn::sin(argument));
    }
    const maths::X87 x = v.x;
    const maths::X87 z = v.z;
    v.x = static_cast<float>((cosine * x) + (sine * z));
    v.z = static_cast<float>((cosine * z) + -(x * sine));
}

// 0x00406460 (x87 code: the lengths, the unit vectors and the dot product in double, the dot product rounded to a
// float; the result is returned unrounded in ST0)
maths::X87 read_turn_angle(const Vec4& a, const Vec4& b)
{
    if (g_vector_sums == VectorSums::kXyz) {
        // (NOT ORIGINAL, round TWIN15 - THUG.exe 0x00405F50: copies made unit by 0x00403820, the dot summed x, y, z
        // and stored, limited to [-1, 1] (NaN passes), its acos stored as a float, times the double degrees per
        // radian and stored)
        Vec4 unit_a = a;
        Vec4 unit_b = b;
        unit_xyz(unit_a);
        unit_xyz(unit_b);
        const auto dot = static_cast<float>(((maths::X87(unit_b.x) * unit_a.x) + (maths::X87(unit_b.y) * unit_a.y)) +
                                            (maths::X87(unit_b.z) * unit_a.z));
        const auto angle = static_cast<float>(maths::x87fn::acos(clamped_cosine(dot)));
        return static_cast<float>(maths::X87(angle) * kXyzDegreesPerRadian);
    }
    maths::X87 ax = a.x;
    maths::X87 ay = a.y;
    maths::X87 az = a.z;
    maths::X87 length = maths::x87fn::sqrt(((az * az) + (ax * ax)) + (ay * ay));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        ax *= scale;
        ay *= scale;
        az *= scale;
    }
    maths::X87 bx = b.x;
    maths::X87 by = b.y;
    maths::X87 bz = b.z;
    length = maths::x87fn::sqrt(((bz * bz) + (by * by)) + (bx * bx));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        bx *= scale;
        by *= scale;
        bz *= scale;
    }
    return maths::x87fn::acos(clamped_cosine(((bz * az) + (bx * ax)) + (by * ay))) *
           kDegreesPerRadian; // (the float at 0x00645468)
}

namespace {
maths::X87 turn_around_axis(const Vec4& a, const Vec4& b, const Vec4& axis, bool clamp);
} // namespace

// 0x00406630
maths::X87 get_turn_around_axis(const Vec4& a, const Vec4& b, const Vec4& axis)
{
    return turn_around_axis(a, b, axis, true);
}

// NOT ORIGINAL (round PHYS11)
maths::X87 get_turn_around_axis_unclamped(const Vec4& a, const Vec4& b, const Vec4& axis)
{
    return turn_around_axis(a, b, axis, false);
}

namespace {
maths::X87 turn_around_axis(const Vec4& a, const Vec4& b, const Vec4& axis, bool clamp)
{
    Vec4 normal = axis;
    maths::X87 length =
        maths::x87fn::sqrt(((maths::X87(normal.z) * normal.z) + (maths::X87(normal.y) * normal.y)) +
                  (maths::X87(normal.x) * normal.x));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        normal.x = static_cast<float>(normal.x * scale);
        normal.y = static_cast<float>(normal.y * scale);
        normal.z = static_cast<float>(normal.z * scale);
    }
    Vec4 from = a;
    Vec4 to = b;
    from.flatten_onto_plane(normal);
    to.flatten_onto_plane(normal);
    length = maths::x87fn::sqrt(((maths::X87(from.z) * from.z) + (maths::X87(from.y) * from.y)) +
                       (maths::X87(from.x) * from.x));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        from.x = static_cast<float>(from.x * scale);
        from.y = static_cast<float>(from.y * scale);
        from.z = static_cast<float>(from.z * scale);
    }
    maths::X87 tx = to.x;
    maths::X87 ty = to.y;
    maths::X87 tz = to.z;
    length = maths::x87fn::sqrt(((tz * tz) + (ty * ty)) + (tx * tx));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        tx *= scale;
        ty *= scale;
        tz *= scale;
    }
    const maths::X87 dot = ((from.z * tz) + (ty * from.y)) + (tx * from.x);
    // Which way round: (normal x from) . to.
    const maths::X87 cx = (maths::X87(from.z) * normal.y) - (maths::X87(from.y) * normal.z);
    const maths::X87 cy = (maths::X87(normal.z) * from.x) - (maths::X87(from.z) * normal.x);
    const maths::X87 cz = (maths::X87(from.y) * normal.x) - (maths::X87(normal.y) * from.x);
    auto side = static_cast<float>(((cz * tz) + (cy * ty)) + (cx * tx));
    // (Unclamped: the cosine as the x87 held it - past 1 or -1 by rounding, acos is NaN.)
    const maths::X87 angle = maths::x87fn::acos(clamp ? clamped_cosine(dot) : dot);
    return side < 0.0F ? -angle : angle;
}
} // namespace

// 0x0041A820
maths::X87 get_distance_squared(const Vec4& a, const Vec4& b)
{
    const maths::X87 dx = maths::X87(a.x) - b.x;
    const maths::X87 dy = maths::X87(a.y) - b.y;
    const maths::X87 dz = maths::X87(a.z) - b.z;
    return (dx * dx) + (dz * dz) + (dy * dy);
}

} // namespace maths
