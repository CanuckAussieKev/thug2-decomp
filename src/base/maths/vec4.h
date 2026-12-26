#pragma once

#include "base/maths/x87.h"
#include "base/core/api.h"

#include <cstdint>

namespace maths {

class Mat4;

// NOT ORIGINAL (round TWIN15) - the order the vector library sums its dot products and squared lengths in. THUG2's
// (kThug2): flatten_onto_plane x, z, y (0x00406080), project_onto x, z, y (0x00406200), change_heading's length
// z, y, x (0x004061A0), read_turn_angle's lengths z, x, y / z, y, x and its dot z, x, y (0x00406460). THUG.exe's
// counterparts (kXyz) sum every one x, y, z - 0x00405AD0, 0x00405CA0, 0x00405C10, 0x00405F50 (whose unit vectors are
// 0x00403820's and whose degrees are the double 57.29577791868205, 0x0062D630). At the 24-bit precision both games ran
// at, the sums' last bits differ on a sloped normal: the ground's gravity flattened onto the floor (and the velocity
// aligned to it) a float step apart (the twin's 20261224-170303 from frame 206). A ported THUG1 career sets it
// (game/rider/career_physics.h kVectorSumsXyz); else THUG2's. set_length (THUG2's 0x0042BBF0, its x87 work
// rounded by the precision in force - round TWINTH15) follows THUG.exe's 0x00434480 under kXyz too: the squared length summed x, y, z, its root and the scale each
// stored as a float. The rest of the library sums alike in both games (len_of / magnitude_squared / make_unit x, y,
// z; dot_vec; cross_vec). Round TWIN16: the matrix-vector products too (Mat4::xform, rotate_vector, offset_local,
// invert_orthonormal, operator*(Vec4, Mat4), Vec4::multiply_by) - under kXyz each component's terms summed row 0, 1, 2,
// 3, as THUG.exe's (mat4.h rows_summed_in_order).
enum class VectorSums : uint8_t {
    kThug2,
    kXyz,
};
void set_vector_sums(VectorSums order);
[[nodiscard]] VectorSums vector_sums();
// NOT ORIGINAL (round TWINTH13) - align_to_plane's dot product summed y, z, then x: THPS4.exe's align (0x004050D0, the
// skater's ground step 0x004BFE87, its ground check 0x004BC229 / 0x004BC239 and 18 other calls) works its flatten
// inline - (n.y v.y + n.z v.z) + n.x v.x, stored, times the normal (0x00402AC0), taken off (0x00405910) - where THUG2's
// (0x004060F0) calls its flatten (0x00406080: x, z, y). A ported THPS4 career sets it (game/rider/career_physics.h
// kAlignDotSumsYzx); else off.
void set_align_dot_yzx(bool on);

// The engine's general-purpose vector: x, y, z plus a w component. Most operations work on all four
// components; Length, Normalize, dot_vec and cross_vec use only x, y, z.
class Vec4 {
public:
    float x, y, z, w;

    // The original also has a Vec4(x, y, z) constructor (0x004022F0) that sets w = 1. Vector stays an
    // aggregate here so it can be written as {x, y, z, w}; use {x, y, z, 1.0f} for that constructor.

    // (0x00402320: the copy assignment - the implicit one; Vec4 stays a trivially copyable aggregate)
    float& operator[](int index);
    [[nodiscard]] THUG2_API float operator[](int index) const;
    // The four components as an array of floats (for the APIs that take one: D3DX, the script's vectors).
    float* data() { return &x; }
    [[nodiscard]] const float* data() const { return &x; }
    Vec4& operator+=(const Vec4& other);
    Vec4& operator-=(const Vec4& other);
    Vec4& operator*=(float scale);
    // 0x00423650: all four components times 1 / divisor (the reciprocal unrounded).
    Vec4& operator/=(float divisor);
    // 0x004FC370 (written out with the skater's core physics): all four components 0 when shorter than `length`
    // (x, y and z). Returns this.
    Vec4& clamp_tiny_to_nothing(float length);
    // 0x004A86D0: any of the four components differs (or is NaN).
    bool operator!=(const Vec4& other) const;
    // 0x0040AED0: all four components equal (NaN is unequal).
    bool operator==(const Vec4& other) const;

    // Removes the part of this vector that lies along `normal` (all four components are adjusted by
    // dot(xyz, normal.xyz) * normal). With a unit-length normal this projects onto the plane.
    Vec4& flatten_onto_plane(const Vec4& normal);
    // Turn this vector into the plane with unit normal `normal`, keeping its length (x, y, z; w becomes 0).
    // If it points straight along the normal, (-normal.z, normal.x, -normal.y) is used as the direction.
    Vec4& align_to_plane(const Vec4& normal);
    // Point along `direction` (assumed unit length), keeping this vector's length. w is scaled too.
    Vec4& change_heading(const Vec4& direction);
    // Keep only the part along unit vector `axis`: axis * dot(this, axis). w is scaled too.
    Vec4& project_onto(const Vec4& axis);
    // Debug output: "[x y z w]".
    void echo_out() const;
    // The x, y or z component with the largest magnitude (ties favour x, then y); `axis` gets 0, 1 or 2.
    float dominant_axis_index(int* axis) const;

    [[nodiscard]] float magnitude_squared() const;
    [[nodiscard]] float len_of() const;
    // Scales x, y, z to length 1. A zero-length vector is left unchanged.
    Vec4& make_unit();
    // 0x0042BBF0: x, y and z scaled to `length` (left alone at length 0 or not a number). Returns this.
    Vec4* set_length(float length);

    // Rotate about the Y axis by 1, 2 or 3 quarter turns (other values do nothing).
    Vec4& turn_quarter_about_y(int quarter_turns);
    // Unit conversions applied to x, y, z (w is unchanged).
    void degree_to_radian_conv();
    void convert_to_degrees();
    void feet_as_inches();
    // x = -x, y = -z, z = y. Purpose not identified yet (looks like a coordinate-system conversion).
    void negate_x_rotate_x90();

    // Turn by `angle` radians about the X / Y axis (the FPU's sine and cosine; w unchanged) - 0x00420A50 / 0x00420A90
    // (src/base/maths/quat_rotation.cpp).
    Vec4& rotate_about_x(float angle);
    Vec4& rotate_about_y(float angle);
    // 0x004882D0 (vector_rotate_z.cpp): the same about the Z axis.
    Vec4& rotate_about_z(float angle);
    // 0x00421440: turn by `angle` radians about `axis` (through a quaternion: w becomes what QuatRotation::SpinBy leaves).
    Vec4& rotate_about_axis(const Vec4& axis, float angle);

    // 0x00434200 (vector_transform.cpp): this = this * `matrix`, all four components (w too: a full 4x4 product,
    // each sum from the w term back to the x / y ones). Returns this.
    Vec4& multiply_by(const Mat4& matrix);
};

Vec4 operator+(const Vec4& a, const Vec4& b);
Vec4 operator-(const Vec4& a, const Vec4& b);
Vec4 operator*(const Vec4& v, float scale);
Vec4 operator*(float scale, const Vec4& v);
Vec4 operator-(const Vec4& v);

float dot_vec(const Vec4& a, const Vec4& b);
// Cross product of the x, y, z parts; w of the result is 0.
Vec4 cross_vec(const Vec4& a, const Vec4& b);

// v times 1 / divisor (all four components).
Vec4 operator/(const Vec4& v, float divisor);
// 0x00423680: the distance between two points (x, y, z: z, x, then y squared and added; unrounded).
maths::X87 get_distance(const Vec4& a, const Vec4& b);
// Whether a and b are more than `degrees` apart (false if either is shorter than 0.5).
bool is_angle_beyond(const Vec4& a, const Vec4& b, float degrees);

// 0x0041A820 (cdecl): the squared distance between the points a and b (x87: (dx * dx + dz * dz) + dy * dy, not
// rounded to float).
maths::X87 get_distance_squared(const Vec4& a, const Vec4& b);

// The angle between a and b in degrees (0 to 180; a zero vector counts as itself).
maths::X87 read_turn_angle(const Vec4& a, const Vec4& b);
// NOT ORIGINAL (round TWIN15) - x and z turned by `angle` about the y axis: x' = cos x + sin z, z' = cos z - sin x, as
// THUG2's inline x87 code (the skater's ground turn 0x00503560, 0x005039F0, the wall bounce 0x005059D0...) and its
// rotate_about_y 0x00420A90 work it - the sine and cosine left unrounded. Under VectorSums::kXyz as THUG.exe's vector
// yaw 0x0042F6D0, which all those places call in THUG1: the angle a float argument, its cosine and sine (the C
// runtime's, 0x005F8670 / 0x005F87A0) each stored as a float.
void turn_about_y(Vec4& v, maths::X87 angle);
// The angle in radians (-pi to pi) from a to b seen along `axis`: both projected onto the plane across it,
// negative when b is clockwise of a.
maths::X87 get_turn_around_axis(const Vec4& a, const Vec4& b, const Vec4& axis);
// NOT ORIGINAL (round PHYS11) - the same with acos taken unclamped, as THPS3's 0x0040FFB0 and THPS4's 0x00405730
// did: when the unit vectors' dot product came out past 1 (or -1) by rounding, the angle is NaN.
maths::X87 get_turn_around_axis_unclamped(const Vec4& a, const Vec4& b, const Vec4& axis);

// A pair of points. Name not confirmed yet: only its constructor (0x00402600) has been seen so far.
struct Seg {
    Vec4 start;
    Vec4 end;

    Seg() = default; // (both ends left unset)
    Seg(const Vec4& from, const Vec4& to);

    // Squared distance from `point` to the closest point on the segment (x, y, z only). If `offset` is given
    // it receives point - closest point, including w.
    float distance_sqr_to_point(const Vec4& point, Vec4* offset = nullptr) const;

    // Squared distance between this segment and `other` (x, y, z only). The closest points are
    // start + s * (end - start) on this segment and other.start + t * (other.end - other.start) on the other;
    // s and t (both in [0, 1]) are written out when the pointers are given. Returned as double: the original
    // leaves it in ST0 unrounded and some callers compare it before storing (ours is computed in floats).
    maths::X87 distance_sqr_to_line(const Seg& other, float* s_out = nullptr, float* t_out = nullptr) const;
};

// Closest points between lines `a` and `b`: point_a = a.start + s * (a.end - a.start), point_b likewise with
// t. With `clamp`, s and t are limited to [0, 1] (segments instead of infinite lines). Returns false, leaving
// the outputs untouched, if either line is shorter than 1e-5 on every axis or they are (nearly) parallel.
bool closest_points_between_lines(const Seg& a, const Seg& b, Vec4& point_a, Vec4& point_b, float& along_a,
                                  float& along_b, bool clamp);

} // namespace maths
