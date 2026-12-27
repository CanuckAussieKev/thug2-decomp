#include "base/maths/x87.h"
#include "base/maths/mat4.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>
#include <array>
#include <span>

#include "base/core/dbg.h"
#include "base/maths/maths.h"
#include "base/maths/trig.h"
#include "base/core/checked_index.h"
#include "base/maths/vec4.h"

namespace maths {
namespace {
constexpr float kDegenerateLengthSquared = 0.0001F; // a vector shorter than this (squared) has no direction
constexpr float kAxisLengthTolerance = 0.01F;       // an axis shorter than this has no angle
constexpr float kClipSpaceExtent = 2.0F;            // the clip volume spans -1 to 1 on each axis
} // namespace

// 0x00404080
Vec4& Mat4::operator[](int index) { return core::at(row, index); }

// 0x00404DD0 (the FPU's FSIN / FCOS, as for Y, Z and the axis number below)
Mat4& make_pitch_matrix(Mat4& matrix, float angle)
{
    const float sine = runtime32::sin(angle);
    const float cosine = runtime32::cos(angle);
    core::at(matrix.row, 0) = {.x = 1.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = 0.0F, .y = cosine, .z = sine, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = 0.0F, .y = -sine, .z = cosine, .w = 0.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return matrix;
}

// 0x00404E20
Mat4& make_yaw_matrix(Mat4& matrix, float angle)
{
    const float sine = runtime32::sin(angle);
    const float cosine = runtime32::cos(angle);
    core::at(matrix.row, 0) = {.x = cosine, .y = 0.0F, .z = -sine, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = sine, .y = 0.0F, .z = cosine, .w = 0.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return matrix;
}

// 0x00404E70
Mat4& make_roll_matrix(Mat4& matrix, float angle)
{
    const float sine = runtime32::sin(angle);
    const float cosine = runtime32::cos(angle);
    core::at(matrix.row, 0) = {.x = cosine, .y = sine, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = -sine, .y = cosine, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = 0.0F, .y = 0.0F, .z = 1.0F, .w = 0.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return matrix;
}

// (round PRECISION2) The exe's statically linked D3DXMatrixMultiply (0x005BFA8C) jumps through D3DX's table
// (0x00684FE4), which its first call fills for the CPU (0x005C3A4A: 3DNow!, else SSE2, else SSE, else the x87 code
// at 0x005BFA92 - the order of products summed in turn). On every CPU the game runs on now that is the SSE2 code,
// 0x005DF4AC: rows 0 and 3 sum their four products in pairs, rows 1 and 2 in turn, each step a float - the same
// operations as d3dx9_43.dll's SSE product, matrix_multiply.
Mat4& get_multiply(Mat4& out, const Mat4& a, const Mat4& b)
{
    matrix_multiply(&out, &a, &b);
    return out;
}

void matrix_multiply(std::span<float, kMatrixFloats> out, std::span<const float, kMatrixFloats> a,
                     std::span<const float, kMatrixFloats> b)
{
    constexpr int kSide = 4;    // rows and columns
    constexpr int kLastRow = 3; // (summed in pairs, as row 0)
    std::array<float, kMatrixFloats> product{};
    for (int i = 0; i < kSide; ++i) {
        for (int j = 0; j < kSide; ++j) {
            const float p0 = core::at(a, (i * kSide) + 0) * core::at(b, (0 * kSide) + j);
            const float p1 = core::at(a, (i * kSide) + 1) * core::at(b, (1 * kSide) + j);
            const float p2 = core::at(a, (i * kSide) + 2) * core::at(b, (2 * kSide) + j);
            const float p3 = core::at(a, (i * kSide) + 3) * core::at(b, (3 * kSide) + j);
            core::at(product, (i * kSide) + j) =
                (i == 0 || i == kLastRow) ? (p0 + p1) + (p2 + p3) : ((p0 + p1) + p2) + p3;
        }
    }
    std::ranges::copy(product, out.begin());
}

void matrix_multiply(Mat4* out, const Mat4* a, const Mat4* b)
{
    matrix_multiply(out->floats(), a->floats(), b->floats());
}

void matrix_multiply(float* out, const float* a, const float* b)
{
    matrix_multiply(std::span<float, kMatrixFloats>(out, kMatrixFloats),
                    std::span<const float, kMatrixFloats>(a, kMatrixFloats),
                    std::span<const float, kMatrixFloats>(b, kMatrixFloats));
}

// The originals build the rotation and call the statically linked D3DXMatrixMultiply(this, &rotation, this).

// 0x00405670
Mat4& Mat4::pitch_locally(float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, make_pitch_matrix(rotation, angle), *this);
}

// 0x0041A6A0 / 0x0041A6D0 / 0x0041A700 (the originals: D3DXMatrixMultiply(this, this, &rotation))
Mat4& Mat4::spin_around_x(float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, *this, make_pitch_matrix(rotation, angle));
}

Mat4& Mat4::rotate_y(float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, *this, make_yaw_matrix(rotation, angle));
}

Mat4& Mat4::spin_around_z(float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, *this, make_roll_matrix(rotation, angle));
}

// 0x0041A730 (the original: D3DXMatrixMultiply(this, this, &rotation) for each angle, as spin_around_x / Y / Z)
Mat4& Mat4::init_from_angles(const Vec4& angles)
{
    reset_to_identity();
    if (angles.x != 0.0F || angles.y != 0.0F || angles.z != 0.0F) {
        Mat4 rotation{};
        matrix_multiply(this, this, &make_pitch_matrix(rotation, angles.x));
        matrix_multiply(this, this, &make_yaw_matrix(rotation, angles.y));
        matrix_multiply(this, this, &make_roll_matrix(rotation, angles.z));
    }
    return *this;
}

Mat4& Mat4::init_from_angles_zxy(const Vec4& angles)
{
    reset_to_identity();
    if (angles.x != 0.0F || angles.y != 0.0F || angles.z != 0.0F) {
        Mat4 rotation{};
        matrix_multiply(this, this, &make_roll_matrix(rotation, angles.z));
        matrix_multiply(this, this, &make_pitch_matrix(rotation, angles.x));
        matrix_multiply(this, this, &make_yaw_matrix(rotation, angles.y));
    }
    return *this;
}

namespace {
bool g_node_angles_zxy = false; // (set_node_angles_zxy)
} // namespace

void set_node_angles_zxy(bool on) { g_node_angles_zxy = on; }

Mat4& Mat4::init_from_node_angles(const Vec4& angles, NodeAngles who)
{
    if (!g_node_angles_zxy) {
        return init_from_angles(angles);
    }
    if (who == NodeAngles::kObject && angles.z == 0.0F && angles.y == 0.0F) {
        return reset_to_identity(); // (THPS3's test: z, y, z)
    }
    return init_from_angles_zxy(angles);
}

// 0x0041A640
Mat4& Mat4::reset_to_identity()
{
    core::at(row, 0) = {.x = 1.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 0.0F};
    core::at(row, 2) = {.x = 0.0F, .y = 0.0F, .z = 1.0F, .w = 0.0F};
    core::at(row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return *this;
}

// 0x0041BA30
Mat4& Mat4::scale_tool(const Vec4& scale)
{
    for (Vec4& vector : row) {
        vector.x *= scale.x;
        vector.y *= scale.y;
        vector.z *= scale.z;
        vector.w *= scale.w;
    }
    return *this;
}

// 0x0048A230
Mat4& Mat4::get_slide(const Vec4& offset)
{
    core::at(row, 3).x += offset.x;
    core::at(row, 3).y += offset.y;
    core::at(row, 3).z += offset.z;
    core::at(row, 3).w += offset.w;
    return *this;
}

// 0x0048A260. Each sum in the original's order (x87, rounded once): x as (row 1 + row 2) + row 0, y and z as
// (row 1 + row 0) + row 2, then the old value.
Mat4& Mat4::offset_local(const Vec4& offset)
{
    auto term = [&](int row_index, int column) {
        return maths::X87(core::at(row, row_index)[column]) * offset[row_index];
    };
    if (vector_sums() == VectorSums::kXyz) {
        // (NOT ORIGINAL, round TWIN16 - THUG.exe 0x00476A60: rows 0, 1, 2, then the old value, for x, y and z)
        for (int column = 0; column < 3; ++column) {
            float& moved = core::at(row, 3)[column];
            moved = static_cast<float>(term(0, column) + term(1, column) + term(2, column) + moved);
        }
        return *this;
    }
    core::at(row, 3).x = static_cast<float>(term(1, 0) + term(2, 0) + term(0, 0) + core::at(row, 3).x);
    core::at(row, 3).y = static_cast<float>(term(1, 1) + term(0, 1) + term(2, 1) + core::at(row, 3).y);
    core::at(row, 3).z = static_cast<float>(term(1, 2) + term(0, 2) + term(2, 2) + core::at(row, 3).z);
    return *this;
}

// 0x0041F470. Each component's sum in the original's order (x87, rounded once): the w row's term and the x row's
// first, then z's, then y's (for x: w, z, y, then x's term last).
Vec4 operator*(const Vec4& v, const Mat4& matrix)
{
    if (vector_sums() == VectorSums::kXyz) {
        return rows_summed_in_order(matrix, v, 4); // (NOT ORIGINAL, round TWIN16 - THUG.exe 0x00438450)
    }
    auto term = [&](int row_index, int column) {
        return maths::X87(core::at(matrix.row, row_index)[column]) * v[row_index];
    };
    Vec4 out{};
    out.w = static_cast<float>(term(3, 3) + term(0, 3) + term(2, 3) + term(1, 3));
    out.z = static_cast<float>(term(3, 2) + term(0, 2) + term(2, 2) + term(1, 2));
    out.y = static_cast<float>(term(3, 1) + term(0, 1) + term(2, 1) + term(1, 1));
    out.x = static_cast<float>(term(3, 0) + term(2, 0) + term(1, 0) + term(0, 0));
    return out;
}

// NOT ORIGINAL (round TWIN16) - mat4.h
Vec4 rows_summed_in_order(const Mat4& matrix, const Vec4& v, int rows)
{
    auto sum = [&](int column) {
        maths::X87 total = maths::X87(core::at(matrix.row, 0)[column]) * v.x;
        total = total + (maths::X87(core::at(matrix.row, 1)[column]) * v.y);
        total = total + (maths::X87(core::at(matrix.row, 2)[column]) * v.z);
        if (rows == 4) {
            total = total + (maths::X87(core::at(matrix.row, 3)[column]) * v.w);
        }
        return static_cast<float>(total);
    };
    return {.x = sum(0), .y = sum(1), .z = sum(2), .w = rows == 4 ? sum(3) : v.w};
}

// 0x00405710
Mat4& Mat4::yaw_locally(float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, make_yaw_matrix(rotation, angle), *this);
}

// 0x004057B0
Mat4& Mat4::roll_in_own_frame(float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, make_roll_matrix(rotation, angle), *this);
}

namespace {
bool g_axis_angle_from_stored_cosine = false; // (not original: round TWIN19)

// (NOT ORIGINAL, round TWIN19) THUG.exe's 0x004048C0 - see set_axis_angle_from_stored_cosine.
Mat4& build_axis_angle_matrix_stored_cosine(Mat4& matrix, const Vec4& axis, float angle)
{
    Vec4 unit = axis;
    unit.make_unit();
    const float x = unit.x;
    const float y = unit.y;
    const float z = unit.z;
    const auto cosine = static_cast<float>(std::cos(static_cast<double>(angle)));
    const auto t = static_cast<float>(1.0 - maths::X87(cosine));
    auto times_t = [t](maths::X87 value) { return static_cast<float>(maths::X87(static_cast<float>(value)) * t); };
    const float xx_t = times_t(1.0 - (maths::X87(x) * x));
    const float yy_t = times_t(1.0 - (maths::X87(y) * y));
    const float zz_t = times_t(1.0 - (maths::X87(z) * z));
    const float yz_t = times_t(maths::X87(y) * z);
    const float zx_t = times_t(maths::X87(z) * x);
    const float xy_t = times_t(maths::X87(x) * y);
    const auto sine = static_cast<float>(std::sin(static_cast<double>(angle)));
    const auto xs = static_cast<float>(maths::X87(x) * sine);
    const auto ys = static_cast<float>(maths::X87(y) * sine);
    const auto zs = static_cast<float>(maths::X87(z) * sine);
    core::at(matrix.row, 0) = {.x = static_cast<float>(1.0 - maths::X87(xx_t)),
                               .y = static_cast<float>(maths::X87(xy_t) + zs),
                               .z = static_cast<float>(maths::X87(zx_t) - ys),
                               .w = 0.0F};
    core::at(matrix.row, 1) = {.x = static_cast<float>(maths::X87(xy_t) - zs),
                               .y = static_cast<float>(1.0 - maths::X87(yy_t)),
                               .z = static_cast<float>(maths::X87(yz_t) + xs),
                               .w = 0.0F};
    core::at(matrix.row, 2) = {.x = static_cast<float>(maths::X87(zx_t) + ys),
                               .y = static_cast<float>(maths::X87(yz_t) - xs),
                               .z = static_cast<float>(1.0 - maths::X87(zz_t)),
                               .w = 0.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return matrix;
}
} // namespace

void set_axis_angle_from_stored_cosine(bool on) { g_axis_angle_from_stored_cosine = on; }

// 0x00404C60
Mat4& build_axis_angle_matrix(Mat4& matrix, const Vec4& axis, float angle)
{
    if (g_axis_angle_from_stored_cosine) {
        return build_axis_angle_matrix_stored_cosine(matrix, axis, angle);
    }
    // As the original's x87 code, rounding where it stores: the axis made unit (x and y kept in registers, z rounded
    // to float), 1 - cos from the FPU's full-precision cosine, the sine rounded to float, the products as below.
    maths::X87 x = axis.x;
    maths::X87 y = axis.y;
    float z = axis.z;
    const maths::X87 length = maths::x87fn::sqrt(((maths::X87(z) * z) + (y * y)) + (x * x));
    if (length > 0.0) {
        const maths::X87 inverse = 1.0 / length;
        x *= inverse;
        y *= inverse;
        z = static_cast<float>(z * inverse);
    }
    const maths::X87 one_minus_cos = 1.0 - maths::x87fn::cos(maths::X87(angle));
    const auto sine = static_cast<float>(maths::x87fn::sin(maths::X87(angle)));
    auto zz = static_cast<float>(1.0 - (maths::X87(z) * z));
    auto xx_t = static_cast<float>((1.0 - (x * x)) * one_minus_cos);
    auto yy_t = static_cast<float>((1.0 - (y * y)) * one_minus_cos);
    auto zz_t = static_cast<float>(zz * one_minus_cos);
    auto xy_t = static_cast<float>(static_cast<float>(y * x) * one_minus_cos);
    auto zy_t = static_cast<float>(z * y * one_minus_cos);
    auto zx_t = static_cast<float>(z * x * one_minus_cos);
    auto xs = static_cast<float>(x * sine);
    const maths::X87 ys = y * sine;
    const maths::X87 zs = maths::X87(z) * sine;
    core::at(matrix.row, 0) = {.x = static_cast<float>(1.0 - xx_t),
                               .y = static_cast<float>(xy_t + zs),
                               .z = static_cast<float>(zx_t - ys),
                               .w = 0.0F};
    core::at(matrix.row, 1) = {.x = static_cast<float>(xy_t - zs),
                               .y = static_cast<float>(1.0 - yy_t),
                               .z = static_cast<float>(zy_t + maths::X87(xs)),
                               .w = 0.0F};
    core::at(matrix.row, 2) = {.x = static_cast<float>(zx_t + ys),
                               .y = static_cast<float>(zy_t - maths::X87(xs)),
                               .z = static_cast<float>(1.0 - zz_t),
                               .w = 0.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return matrix;
}

// 0x00404100 (the original calls the statically linked D3DXMatrixMultiply)
Mat4& Mat4::operator=(const MatrixProduct& product)
{
    get_multiply(*this, *product.left, *product.right);
    return *this;
}

// 0x0040AF60 (x87: the sums kept in registers, each stored once; `in` may be `out`)
Vec4& Mat4::xform(Vec4& out, const Vec4& in) const
{
    if (vector_sums() == VectorSums::kXyz) {
        out = rows_summed_in_order(*this, in, 4); // (NOT ORIGINAL, round TWIN16 - THUG.exe 0x00402140)
        return out;
    }
    const maths::X87 x = in.x;
    const maths::X87 y = in.y;
    const maths::X87 z = in.z;
    const maths::X87 w = in.w;
    const maths::X87 rx =
        (((core::at(row, 3).x * w) + (core::at(row, 1).x * y)) + (core::at(row, 2).x * z)) + (x * core::at(row, 0).x);
    const maths::X87 ry =
        (((core::at(row, 3).y * w) + (core::at(row, 1).y * y)) + (core::at(row, 0).y * x)) + (core::at(row, 2).y * z);
    const maths::X87 rz =
        (((core::at(row, 3).z * w) + (core::at(row, 1).z * y)) + (core::at(row, 0).z * x)) + (core::at(row, 2).z * z);
    const maths::X87 rw =
        (((core::at(row, 3).w * w) + (core::at(row, 1).w * y)) + (core::at(row, 0).w * x)) + (core::at(row, 2).w * z);
    out = {.x = static_cast<float>(rx), .y = static_cast<float>(ry), .z = static_cast<float>(rz), .w = static_cast<float>(rw)};
    return out;
}

// 0x0040B000
Vec4& Mat4::carry_point_through(Vec4& out, const Vec4& in) const
{
    const maths::X87 x = in.x;
    const maths::X87 y = in.y;
    const maths::X87 z = in.z;
    const maths::X87 rx =
        (((core::at(row, 2).x * z) + (core::at(row, 1).x * y)) + (x * core::at(row, 0).x)) + core::at(row, 3).x;
    const maths::X87 ry =
        (((core::at(row, 2).y * z) + (core::at(row, 1).y * y)) + (core::at(row, 0).y * x)) + core::at(row, 3).y;
    const maths::X87 rz =
        (((core::at(row, 2).z * z) + (core::at(row, 1).z * y)) + (core::at(row, 0).z * x)) + core::at(row, 3).z;
    const maths::X87 rw =
        (((core::at(row, 2).w * z) + (core::at(row, 1).w * y)) + (core::at(row, 0).w * x)) + core::at(row, 3).w;
    out = {.x = static_cast<float>(rx), .y = static_cast<float>(ry), .z = static_cast<float>(rz), .w = static_cast<float>(rw)};
    return out;
}

// 0x0040B090
Vec4& Mat4::rotate_vector(Vec4& out, const Vec4& in) const
{
    if (vector_sums() == VectorSums::kXyz) {
        out = rows_summed_in_order(*this, in, 3); // (NOT ORIGINAL, round TWIN16 - THUG.exe 0x00415900)
        return out;
    }
    const maths::X87 x = in.x;
    const maths::X87 y = in.y;
    const maths::X87 z = in.z;
    const float w = in.w;
    const maths::X87 rx = ((core::at(row, 2).x * z) + (core::at(row, 1).x * y)) + (x * core::at(row, 0).x);
    const maths::X87 ry = ((core::at(row, 2).y * z) + (core::at(row, 1).y * y)) + (core::at(row, 0).y * x);
    const maths::X87 rz = ((core::at(row, 2).z * z) + (core::at(row, 1).z * y)) + (core::at(row, 0).z * x);
    out = {.x = static_cast<float>(rx), .y = static_cast<float>(ry), .z = static_cast<float>(rz), .w = w};
    return out;
}

// 0x00416D80
bool Mat4::operator==(const Mat4& other) const
{
    for (int i = 0; i < 4; ++i) {
        const Vec4& mine = core::at(row, i);
        const Vec4& theirs = core::at(other.row, i);
        for (int j = 0; j < 4; ++j) {
            if (!(mine[j] == theirs[j])) {
                return false;
            }
        }
    }
    return true;
}

// 0x0040B100
Mat4& Mat4::scale_rows(const Vec4& scale)
{
    const std::array<float, 3> factors = {{scale.x, scale.y, scale.z}};
    for (int i = 0; i < 3; ++i) {
        core::at(row, i).x *= core::at(factors, i);
        core::at(row, i).y *= core::at(factors, i);
        core::at(row, i).z *= core::at(factors, i);
        core::at(row, i).w *= core::at(factors, i);
    }
    return *this;
}

// 0x004062D0
float get_angle_in_plane(const Mat4& matrix, const Vec4& v, int ref_axis, int normal_axis)
{
    const Vec4& normal = core::at(matrix.row, normal_axis);
    const Vec4& ref = core::at(matrix.row, ref_axis);

    Vec4 in_plane = v;
    in_plane.flatten_onto_plane(normal);
    if ((in_plane.z * in_plane.z) + (in_plane.x * in_plane.x) + (in_plane.y * in_plane.y) < kDegenerateLengthSquared) {
        return 0.0F;
    }
    in_plane.make_unit();

    float cosine = (in_plane.z * ref.z) + (in_plane.y * ref.y) + (in_plane.x * ref.x);
    if (!(cosine <= 1.0F)) { // NaN also becomes 1, as in the original
        cosine = 1.0F;
    } else if (cosine < -1.0F) {
        cosine = -1.0F;
    }
    const float angle = runtime32::acos(cosine);

    // Which way round: compare ref x in_plane with the plane normal on its largest axis.
    const Vec4 cross{.x = (ref.y * in_plane.z) - (ref.z * in_plane.y),
                     .y = (ref.z * in_plane.x) - (ref.x * in_plane.z),
                     .z = (ref.x * in_plane.y) - (ref.y * in_plane.x),
                     .w = 0.0F};
    int axis = 0;
    const bool cross_positive = cross.dominant_axis_index(&axis) > 0.0F;
    const bool normal_positive = normal[axis] > 0.0F;
    return cross_positive == normal_positive ? angle : -angle;
}

// 0x00405310 (x87: the trace and the length stay on the FPU; the three differences are stored as floats - z's unrounded
// difference squared against its float - and the angle is FPATAN's)
void Mat4::get_rotation_axis_angle(Vec4& axis, float& angle) const
{
    const maths::X87 trace = ((maths::X87(core::at(row, 1).y) + core::at(row, 0).x) + core::at(row, 2).z) - 1.0; // 2 cos(angle)
    const auto x = static_cast<float>(maths::X87(core::at(row, 1).z) - core::at(row, 2).y);
    const auto y = static_cast<float>(maths::X87(core::at(row, 2).x) - core::at(row, 0).z);
    const maths::X87 z_difference = maths::X87(core::at(row, 0).y) - core::at(row, 1).x;
    const auto z = static_cast<float>(z_difference);
    const maths::X87 length = // 2 sin(angle)
        maths::x87fn::sqrt(((z_difference * z) + (maths::X87(x) * x)) + (maths::X87(y) * y));

    if (length > 0.0) {
        const maths::X87 inv = 1.0 / length;
        axis = {.x = static_cast<float>(x * inv), .y = static_cast<float>(y * inv), .z = static_cast<float>(z * inv),
                .w = static_cast<float>(inv)};
    } else { // (also a NaN length)
        axis = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    }
    angle = static_cast<float>(maths::x87fn::atan2(length, trace));

    if (!(length <= kAxisLengthTolerance) || !(trace <= 0.0)) {
        return;
    }

    // Near 180 degrees the differences above vanish: rebuild the axis from the largest diagonal element.
    // (Compared as in the original, so NaNs choose the same case.)
    const float m00 = core::at(row, 0).x;
    const float m11 = core::at(row, 1).y;
    const float m22 = core::at(row, 2).z;
    const Vec4 y_largest{.x = core::at(row, 1).x + core::at(row, 0).y,
                         .y = m11 + 1.0F + m11 + 1.0F,
                         .z = core::at(row, 1).z + core::at(row, 2).y,
                         .w = 1.0F};
    const Vec4 x_largest{.x = m00 + 1.0F + m00 + 1.0F,
                         .y = core::at(row, 1).x + core::at(row, 0).y,
                         .z = core::at(row, 0).z + core::at(row, 2).x,
                         .w = 1.0F};
    const Vec4 z_largest{.x = core::at(row, 0).z + core::at(row, 2).x,
                         .y = core::at(row, 1).z + core::at(row, 2).y,
                         .z = m22 + 1.0F + m22 + 1.0F,
                         .w = 1.0F};
    if (!(m00 > m11)) {
        axis = m11 > m22 ? y_largest : z_largest;
    } else {
        axis = m00 > m22 ? x_largest : z_largest;
    }
    axis.make_unit();
}

// 0x00405850
void Mat4::turn_in_own_frame(const Vec4& angles)
{
    if (angles.x != 0.0F) {
        pitch_locally(angles.x);
    }
    if (angles.y != 0.0F) {
        yaw_locally(angles.y);
    }
    if (angles.z != 0.0F) {
        roll_in_own_frame(angles.z);
    }
}

// 0x00404BA0
void Mat4::echo_out() const
{
    debug::printf("-----------------\n");
    for (const Vec4& vector : row) {
        debug::printf("%f %f %f %f\n", vector.x, vector.y, vector.z, vector.w);
    }
    debug::printf("-----------------\n");
}

namespace {
SquareUpSums g_square_up_sums = SquareUpSums::kZyx; // (not original: round TWIN14)
} // namespace
void set_square_up_sums(SquareUpSums order) { g_square_up_sums = order; }
SquareUpSums square_up_sums() { return g_square_up_sums; }

// 0x00405170
Mat4& Mat4::square_up_axes(int axis)
{
    int best_index = axis + 1;
    if (best_index == 3) {
        best_index = 0;
    }
    int c_index = best_index + 1;
    if (c_index == 3) {
        c_index = 0;
    }
    const Vec4& axis_row = core::at(row, axis);
    Vec4& best_row = core::at(row, best_index);
    Vec4& third_row = core::at(row, c_index);

    // b = c x a and c = a x b, written out in the original's operand order.
    auto rebuild_b = [&] {
        best_row = {.x = (axis_row.z * third_row.y) - (axis_row.y * third_row.z),
                    .y = (third_row.z * axis_row.x) - (axis_row.z * third_row.x),
                    .z = (axis_row.y * third_row.x) - (third_row.y * axis_row.x),
                    .w = 0.0F};
        best_row.make_unit();
    };
    auto rebuild_c = [&] {
        third_row = {.x = (best_row.z * axis_row.y) - (best_row.y * axis_row.z),
                     .y = (best_row.x * axis_row.z) - (axis_row.x * best_row.z),
                     .z = (axis_row.x * best_row.y) - (best_row.x * axis_row.y),
                     .w = 0.0F};
        third_row.make_unit();
    };

    // The two dot products summed z, y, x and kept in the x87's registers, as 0x00405170-0x004051CD do (round PHYS24:
    // summed x, y, z they differ in the last bit - two near-zero dots then chose the other row to rebuild first, and the
    // skater's matrix drifted another way from frame 17 of THPS4's recordings, its own 0x00403370 being the same).
    // (NOT ORIGINAL, round TWIN14: under SquareUpSums::kYxz summed y, x, z, each stored as a float - THUG.exe
    // 0x00404C60-0x00404CDD - and compared the same way: a NaN rebuilds the third row first, as here.)
    const bool yxz = g_square_up_sums == SquareUpSums::kYxz;
    const maths::X87 c_dot_a =
        yxz ? maths::X87(static_cast<float>(((maths::X87(third_row.y) * axis_row.y) +
                                             (maths::X87(third_row.x) * axis_row.x)) +
                                            (maths::X87(third_row.z) * axis_row.z)))
            : ((maths::X87(third_row.z) * axis_row.z) + (maths::X87(third_row.y) * axis_row.y)) +
                  (maths::X87(third_row.x) * axis_row.x);
    const maths::X87 a_dot_b =
        yxz ? maths::X87(static_cast<float>(((maths::X87(axis_row.y) * best_row.y) +
                                             (maths::X87(axis_row.x) * best_row.x)) +
                                            (maths::X87(axis_row.z) * best_row.z)))
            : ((maths::X87(axis_row.z) * best_row.z) + (maths::X87(axis_row.y) * best_row.y)) +
                  (maths::X87(axis_row.x) * best_row.x);
    if (maths::x87fn::fabs(c_dot_a) < maths::x87fn::fabs(a_dot_b)) {
        rebuild_b();
        rebuild_c();
    } else {
        rebuild_c();
        rebuild_b();
    }
    return *this;
}

// 0x00405480 (the lengths on the FPU, maths::X87 - row 1's stored as a float first - and each compared with 0.99f,
// 0x00645450: a NaN length counts as long enough)
bool Mat4::restore_right_angles()
{
    constexpr float kMinLength = 0.99F;
    const maths::X87 length1 =
        static_cast<float>(maths::x87fn::sqrt(((maths::X87(core::at(row, 1).x) * core::at(row, 1).x) +
                                      (maths::X87(core::at(row, 1).y) * core::at(row, 1).y)) +
                                     (maths::X87(core::at(row, 1).z) * core::at(row, 1).z)));
    const maths::X87 length2 = maths::x87fn::sqrt(((maths::X87(core::at(row, 2).x) * core::at(row, 2).x) +
                                      (maths::X87(core::at(row, 2).y) * core::at(row, 2).y)) +
                                     (maths::X87(core::at(row, 2).z) * core::at(row, 2).z));
    const maths::X87 length0 = maths::x87fn::sqrt(((maths::X87(core::at(row, 0).z) * core::at(row, 0).z) +
                                      (maths::X87(core::at(row, 0).x) * core::at(row, 0).x)) +
                                     (maths::X87(core::at(row, 0).y) * core::at(row, 0).y));
    const bool short0 = length0 < kMinLength;
    const bool short1 = length1 < kMinLength;
    const bool short2 = length2 < kMinLength;

    auto rebuild = [](Vec4& target, const Vec4& a, const Vec4& b) {
        Vec4 cross = cross_vec(a, b);
        target = cross.make_unit();
    };
    if (static_cast<int>(short0) + static_cast<int>(short1) + static_cast<int>(short2) >= 2) {
        reset_to_identity();
        return true;
    }
    if (short0) {
        rebuild(core::at(row, 0), core::at(row, 1), core::at(row, 2));
    } else if (short1) {
        rebuild(core::at(row, 1), core::at(row, 2), core::at(row, 0));
    } else if (short2) {
        rebuild(core::at(row, 2), core::at(row, 0), core::at(row, 1));
    } else {
        return false;
    }
    return true;
}

// 0x00404EC0
Mat4& build_axis_angle_matrix(Mat4& matrix, AxisAngle axis_angle)
{
    const auto axis = axis_angle.axis;
    const auto angle = axis_angle.angle;
    const float sine = runtime32::sin(angle);
    const float cosine = runtime32::cos(angle);
    const int first_axis = (axis + 1) % 3;
    const int second_axis = (axis + 2) % 3;
    core::at(matrix.row, 0) = {.x = 1.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = 0.0F, .y = 0.0F, .z = 1.0F, .w = 0.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    core::at(matrix.row, first_axis)[first_axis] = cosine;
    core::at(matrix.row, first_axis)[second_axis] = sine;
    core::at(matrix.row, second_axis)[first_axis] = -sine;
    core::at(matrix.row, second_axis)[second_axis] = cosine;
    return matrix;
}

// 0x00404F50
Mat4& create_look_at_matrix(Mat4& matrix, const Vec4& eye, const Vec4& target, const Vec4& up)
{
    float fx = target.x - eye.x;
    float fy = target.y - eye.y;
    float fz = target.z - eye.z;
    const float length = maths::x87fn::sqrt((fy * fy) + (fx * fx) + (fz * fz));
    if (length > 0.0F) {
        const float scale = 1.0F / length;
        fx *= scale;
        fy *= scale;
        fz *= scale;
    }
    // right = forward x up, true_up = right x forward
    const float rx = (fy * up.z) - (fz * up.y);
    const float ry = (fz * up.x) - (fx * up.z);
    const float rz = (fx * up.y) - (fy * up.x);
    const float ux = (ry * fz) - (rz * fy);
    const float uy = (rz * fx) - (rx * fz);
    const float uz = (rx * fy) - (ry * fx);

    core::at(matrix.row, 0) = {.x = rx, .y = ux, .z = fx, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = ry, .y = uy, .z = fy, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = rz, .y = uz, .z = fz, .w = 0.0F};
    core::at(matrix.row, 3) = {.x = -((rz * eye.z) + (ry * eye.y) + (rx * eye.x)),
                               .y = -((uz * eye.z) + (uy * eye.y) + (ux * eye.x)),
                               .z = -((fy * eye.y) + (fx * eye.x) + (fz * eye.z)),
                               .w = 1.0F};
    return matrix;
}

// 0x00405080
Mat4& create_orthographic_matrix(Mat4& matrix, Orthographic view)
{
    const auto width = view.width;
    const auto height = view.height;
    const auto near_depth = view.near_depth_;
    const auto far_depth = view.far_depth_;
    core::at(matrix.row, 0) = {.x = kClipSpaceExtent / width, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = 0.0F, .y = kClipSpaceExtent / height, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = 0.0F, .y = 0.0F, .z = kClipSpaceExtent / (far_depth - near_depth), .w = 0.0F};
    core::at(matrix.row,
             3) = {.x = 0.0F, .y = 0.0F, .z = -((near_depth + far_depth) / (far_depth - near_depth)), .w = 1.0F};
    return matrix;
}

// 0x004050F0
Mat4& create_perspective_matrix(Mat4& matrix, Perspective view)
{
    const auto fov = view.fov;
    const auto aspect = view.aspect;
    const auto near_depth = view.near_depth_;
    const auto far_depth = view.far_depth_;
    // (x87: q and the cotangent of FSIN / FCOS kept on the FPU until stored)
    const maths::X87 depth_ratio = far_depth / (maths::X87(far_depth) - near_depth);
    const maths::X87 half_fov = maths::X87(fov) * 0.5F;
    const maths::X87 cot = maths::x87fn::cos(half_fov) / maths::x87fn::sin(half_fov);
    core::at(matrix.row, 0) = {.x = static_cast<float>(aspect * cot), .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 1) = {.x = 0.0F, .y = static_cast<float>(cot), .z = 0.0F, .w = 0.0F};
    core::at(matrix.row, 2) = {.x = 0.0F, .y = 0.0F, .z = static_cast<float>(depth_ratio), .w = 1.0F};
    core::at(matrix.row, 3) = {.x = 0.0F, .y = 0.0F, .z = static_cast<float>(-(depth_ratio * near_depth)), .w = 0.0F};
    return matrix;
}

// 0x00405950
Mat4& Mat4::spin_by(const Vec4& axis, float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, *this, build_axis_angle_matrix(rotation, axis, angle));
}

// 0x005772A0 (the original: D3DXMatrixMultiply(this, &rotation, this))
Mat4& Mat4::turn_in_own_frame(const Vec4& axis, float angle)
{
    Mat4 rotation{};
    return get_multiply(*this, build_axis_angle_matrix(rotation, axis, angle), *this);
}

// 0x00404120 (each element as scale * element on the FPU: a NaN times a NaN gives the FPU's NaN)
Mat4& Mat4::operator*=(float scale)
{
    if (scale != 1.0F) {
        for (Vec4& vector : row) {
            for (float* component : {&vector.x, &vector.y, &vector.z, &vector.w}) {
                *component = scale * *component;
            }
        }
    }
    return *this;
}

// 0x004048D0
Mat4& Mat4::set_from_euler_angles(float x, float y, float z)
{
    // As the original's x87 code: the cosines and sin z stored as floats, sin x and sin y kept on the FPU at full
    // precision (their products rounded by the precision in force), the sums too until each element is stored; cos x * sin y stored
    // once and reused.
    const float cx = runtime32::cos(x);
    const float cy = runtime32::cos(y);
    const float cz = runtime32::cos(z);
    const float sz = runtime32::sin(z);
    auto cxsy = static_cast<float>(maths::x87fn::sin(maths::X87(y)) * cx);
    const maths::X87 sysx = maths::x87fn::sin(maths::X87(y)) * maths::x87fn::sin(maths::X87(x));
    auto narrow = [](maths::X87 v) { return static_cast<float>(v); };
    core::at(row, 0) = {.x = narrow(maths::X87(cz) * cy),
                        .y = narrow(-(maths::X87(sz) * cy)),
                        .z = -runtime32::sin(y),
                        .w = 0.0F};
    core::at(row, 1) = {.x = narrow((maths::X87(sz) * cx) - (sysx * cz)),
                        .y = narrow((sysx * sz) + (maths::X87(cz) * cx)),
                        .z = narrow(-(maths::x87fn::sin(maths::X87(x)) * cy)),
                        .w = 0.0F};
    core::at(row, 2) = {.x = narrow((maths::X87(cxsy) * cz) + (maths::x87fn::sin(maths::X87(x)) * sz)),
                        .y = narrow((maths::x87fn::sin(maths::X87(x)) * cz) - (maths::X87(cxsy) * sz)),
                        .z = narrow(maths::X87(cy) * cx),
                        .w = 0.0F};
    core::at(row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return *this;
}

namespace {

// Element (r, c), treating the four row vectors as a 4x4 array.
float get_at(const Mat4& matrix, int row_index, int column) { return core::at(matrix.row, row_index)[column]; }

// The row and column left out of a minor.
struct Skipped {
    int skip_row_{};
    int skip_col_{};
};

// Determinant of the 3x3 matrix left after removing row `skip_row` and column `skip_col`, expanded along its
// first row in the same order as the original: a(ei - fh) - b(di - fg) + c(dh - eg) - on the FPU (maths::X87: each
// operation rounded by the precision in force).
maths::X87 minor(const Mat4& matrix, Skipped skipped)
{
    const auto skip_row = skipped.skip_row_;
    const auto skip_col = skipped.skip_col_;
    std::array<int, 3> rows{};
    std::array<int, 3> columns{};
    for (int i = 0, kept = 0; i < 4; ++i) {
        if (i != skip_row) {
            core::at(rows, kept++) = i;
        }
    }
    for (int i = 0, kept = 0; i < 4; ++i) {
        if (i != skip_col) {
            core::at(columns, kept++) = i;
        }
    }
    const maths::X87 m00 = get_at(matrix, core::at(rows, 0), core::at(columns, 0));
    const maths::X87 m01 = get_at(matrix, core::at(rows, 0), core::at(columns, 1));
    const maths::X87 m02 = get_at(matrix, core::at(rows, 0), core::at(columns, 2));
    const maths::X87 m10 = get_at(matrix, core::at(rows, 1), core::at(columns, 0));
    const maths::X87 m11 = get_at(matrix, core::at(rows, 1), core::at(columns, 1));
    const maths::X87 m12 = get_at(matrix, core::at(rows, 1), core::at(columns, 2));
    const maths::X87 m20 = get_at(matrix, core::at(rows, 2), core::at(columns, 0));
    const maths::X87 m21 = get_at(matrix, core::at(rows, 2), core::at(columns, 1));
    const maths::X87 m22 = get_at(matrix, core::at(rows, 2), core::at(columns, 2));
    return (m00 * ((m11 * m22) - (m12 * m21))) - (m01 * ((m10 * m22) - (m12 * m20))) +
           (m02 * ((m10 * m21) - (m11 * m20)));
}

} // namespace

// 0x004041E0
maths::X87 Mat4::get_det() const
{
    return (get_at(*this, 0, 0) * minor(*this, {.skip_row_ = 0, .skip_col_ = 0})) -
           (get_at(*this, 0, 1) * minor(*this, {.skip_row_ = 0, .skip_col_ = 1})) +
           (get_at(*this, 0, 2) * minor(*this, {.skip_row_ = 0, .skip_col_ = 2})) -
           (get_at(*this, 0, 3) * minor(*this, {.skip_row_ = 0, .skip_col_ = 3}));
}

// 0x004043A0
Mat4& Mat4::get_adjugate(const Mat4& source)
{
    for (int row_index = 0; row_index < 4; ++row_index) {
        for (int column = 0; column < 4; ++column) {
            auto cofactor = static_cast<float>(minor(source, {.skip_row_ = column, .skip_col_ = row_index}));
            core::at(row, row_index)[column] = (((row_index + column) & 1) != 0) ? -cofactor : cofactor;
        }
    }
    return *this;
}

// 0x00416DF0 (the dot products summed on the FPU)
Mat4& Mat4::invert_orthonormal()
{
    const maths::X87 tx = core::at(row, 3).x;
    const maths::X87 ty = core::at(row, 3).y;
    const maths::X87 tz = core::at(row, 3).z;
    if (vector_sums() == VectorSums::kXyz) {
        // (NOT ORIGINAL, round TWIN16 - THUG.exe 0x004866B0: each row's dot with the translation summed x, y, z)
        for (int i = 0; i < 3; ++i) {
            const Vec4& axis = core::at(row, i);
            core::at(row, 3)[i] = static_cast<float>(-(((tx * axis.x) + (ty * axis.y)) + (tz * axis.z)));
        }
    } else {
        core::at(row, 3).x =
            static_cast<float>(-(((ty * core::at(row, 0).y) + (tz * core::at(row, 0).z)) + (tx * core::at(row, 0).x)));
        core::at(row, 3).y =
            static_cast<float>(-(((tz * core::at(row, 1).z) + (ty * core::at(row, 1).y)) + (tx * core::at(row, 1).x)));
        core::at(row, 3).z =
            static_cast<float>(-(((tz * core::at(row, 2).z) + (ty * core::at(row, 2).y)) + (tx * core::at(row, 2).x)));
    }
    std::swap(core::at(row, 0).y, core::at(row, 1).x);
    std::swap(core::at(row, 0).z, core::at(row, 2).x);
    std::swap(core::at(row, 1).z, core::at(row, 2).y);
    return *this;
}

// 0x00405600
Mat4& Mat4::upend()
{
    Mat4 adjugate{};
    adjugate.get_adjugate(*this);
    const maths::X87 determinant = get_det();
    if (determinant != 1.0) { // (a NaN scales too)
        adjugate *= static_cast<float>(1.0 / determinant);
    }
    *this = adjugate;
    return *this;
}

// 0x00404AB0
Vec4& Mat4::get_euler_angles(Vec4& out) const
{
    float sin_y = core::at(row, 0).z;
    if (sin_y > 1.0F) { // (a NaN passes, as in the original: its asin is NaN)
        sin_y = 1.0F;
    } else if (sin_y < -1.0F) {
        sin_y = -1.0F;
    }

    // (the original: -asin (its C runtime's), FCOS of it unrounded; the cosine and its reciprocals stay on the FPU
    // until stored)
    bool above = false;
    maths::Inverses inverses{.inverse = 0.0, .negative = 0.0};
    const float y = maths::neg_asin_cos({.value = sin_y, .limit = 0.005F}, &above, &inverses);
    const maths::X87 inverse = inverses.inverse;
    const maths::X87 neg_inverse = inverses.negative;
    float x = 0.0F;
    float z = 0.0F;
    if (above) {
        auto inv = static_cast<float>(inverse);
        auto neg_inv = static_cast<float>(neg_inverse);
        x = fast_atan2(neg_inv * core::at(row, 1).z, inv * core::at(row, 2).z);
        z = fast_atan2(neg_inv * core::at(row, 0).y, inv * core::at(row, 0).x);
    } else {
        // Gimbal lock: X and Z rotate about the same axis, so put it all in Z.
        x = 0.0F;
        z = fast_atan2(core::at(row, 1).x, core::at(row, 1).y);
    }
    out = {.x = x, .y = y, .z = z, .w = 1.0F};
    return out;
}

} // namespace maths
