// The collision code's intersection tests.

#include "base/maths/x87.h"
#include "engine/render/coll_tests.h"

#include <cmath>
#include <span>

#include "base/core/checked_index.h"
#include "base/core/dbg.h"
#include "base/maths/vec4.h"
#include "engine/render/collision_state.h"

namespace render {

constexpr maths::X87 kCrossTermFactor = 2.0; // the quadratic form's mixed terms are doubled

namespace {

constexpr float kMinDeterminant = 0.03F;
constexpr float kBoundSlack = 1.00001F;
constexpr float kParallel = 1e-11F;
// A segment whose direction is this close to across the triangle's normal (squared, relative) counts as parallel
// to it (0x006453D4).
constexpr float kParallelSegment = 1e-4F;

float get_difference(float a, float b) { return static_cast<float>(maths::X87(a) - b); }

// A plane distance this small counts as on the plane (0x006453B8).
constexpr float kOnPlane = 0.00001F;

float get_component(const maths::Vec4& v, int axis)
{
    if (axis == 0) {
        return v.x;
    }
    return axis == 1 ? v.y : v.z;
}

// Where the triangle edge from `a` to `b` - plane distances da and db, on either side - meets the plane:
// a + (b - a) da / (da - db); a itself when the distances are (nearly) equal. Rounded as the original's x87 code
// does it for P (and for Q on v0 v2): the x and w parts of (b - a) da rounded before the division, y and z not.
maths::Vec4 edge_crossing(const maths::Vec4& a, const maths::Vec4& b, float da, float db)
{
    const maths::X87 difference = maths::X87(da) - db;
    if (!(maths::x87fn::fabs(difference) > kOnPlane)) {
        return a;
    }
    const maths::X87 ex = maths::X87(b.x) - a.x;
    const maths::X87 ey = maths::X87(b.y) - a.y;
    const float ez = get_difference(b.z, a.z);
    const float ew = get_difference(b.w, a.w);
    auto sx = static_cast<float>(ex * da);
    auto sw = static_cast<float>(maths::X87(ew) * da);
    auto inverse = static_cast<float>(1.0 / difference);
    maths::Vec4 point{};
    point.x = static_cast<float>(maths::X87(static_cast<float>(maths::X87(sx) * inverse)) + a.x);
    point.y = static_cast<float>(maths::X87(static_cast<float>(ey * da * inverse)) + a.y);
    point.z = static_cast<float>((maths::X87(ez) * da * inverse) + a.z);
    point.w = static_cast<float>(maths::X87(static_cast<float>(maths::X87(sw) * inverse)) + a.w);
    return point;
}

// The same as Q's other form computes it: (b - a) da rounded part by part, divided by (da - db) as a float
// (maths::operator/), added to a.
maths::Vec4 edge_crossing_scaled(const maths::Vec4& a, const maths::Vec4& b, float da, float db)
{
    const maths::X87 difference = maths::X87(da) - db;
    if (!(maths::x87fn::fabs(difference) > kOnPlane)) {
        return a;
    }
    const float ez = get_difference(b.z, a.z);
    const float ew = get_difference(b.w, a.w);
    const maths::Vec4 scaled{.x = static_cast<float>((maths::X87(b.x) - a.x) * da),
                             .y = static_cast<float>((maths::X87(b.y) - a.y) * da),
                             .z = static_cast<float>(maths::X87(ez) * da),
                             .w = static_cast<float>(maths::X87(ew) * da)};
    const maths::Vec4 step = maths::operator/(scaled, static_cast<float>(difference));
    return {.x = a.x + step.x, .y = step.y + a.y, .z = step.z + a.z, .w = step.w + a.w};
}

// Whether a point is on the rect's side of a side's line: the line value at or above 0 when the rect lies towards
// positive values, else at or below.
bool get_inside(bool towards_positive, maths::X87 value) { return towards_positive ? value >= 0.0 : value <= 0.0; }

// A corner's distance from the rect's plane, 0 when it's within kOnPlane of it.
float snap_to_plane(float distance) { return maths::x87fn::fabs(distance) < kOnPlane ? 0.0F : distance; }

// NOT ORIGINAL (round PHYS7) - CollisionMaths::kRenderWare's line-triangle test, as THPS3.exe 0x0051D690 (RenderWare's
// world-sector line test) works it out: the same one-sided test as THUG2's with RenderWare's bounds - a determinant
// over 1e-8, the barycentric coordinates and the distance from -1e-5 x det to det + 1e-5 x det - in its own order of
// operations, every one rounded to a float (its x87 ran at Direct3D's 24-bit precision: base/maths/fpu_precision.h).
constexpr float kRenderWareMinDeterminant = 9.99999994e-9F; // 0x00590098
constexpr float kRenderWareEdgeSlack = -9.99999975e-6F;     // 0x00590094

bool renderware_ray_hits_triangle(const maths::Vec4& start, const maths::Vec4& direction, const maths::Vec4& v0,
                                  const maths::Vec4& v1, const maths::Vec4& v2, float* hit_distance)
{
    const float e1x = v1.x - v0.x;
    const float e1y = v1.y - v0.y;
    const float e1z = v1.z - v0.z;
    const float e2x = v2.x - v0.x;
    const float e2y = v2.y - v0.y;
    const float e2z = v2.z - v0.z;
    const float dx = direction.x;
    const float dy = direction.y;
    const float dz = direction.z;
    // p = direction x e2
    const float px = (dy * e2z) - (dz * e2y);
    const float py = (dz * e2x) - (dx * e2z);
    const float pz = (dx * e2y) - (dy * e2x);
    const float det = ((py * e1y) + (px * e1x)) + (pz * e1z);
    if (!(det > kRenderWareMinDeterminant)) {
        return false;
    }
    const float low = det * kRenderWareEdgeSlack;
    const float high = det - low;
    const float sx = start.x - v0.x;
    const float sy = start.y - v0.y;
    const float sz = start.z - v0.z;
    const float u = ((sy * py) + (sx * px)) + (sz * pz);
    if (u < low || !(u <= high)) {
        return false;
    }
    // q = s x e1
    const float qx = (sy * e1z) - (sz * e1y);
    const float qy = (sz * e1x) - (sx * e1z);
    const float qz = (sx * e1y) - (sy * e1x);
    const float v = ((dy * qy) + (dx * qx)) + (dz * qz);
    if (v < low || !((v + u) <= high)) {
        return false;
    }
    const float along = ((qy * e2y) + (qx * e2x)) + (qz * e2z);
    if (along < low || !(along <= high)) {
        return false;
    }
    *hit_distance = along / det;
    return true;
}

// NOT ORIGINAL (round TWIN14) - CollisionMaths::kThug1's line-triangle test, as THUG.exe 0x00415C70 works it: THUG2's
// test (the same bounds, 0.03 and 1.00001 x det - a double there, 0x0062E2F8 -, the same NaN passes), in THUG1's own
// order of operations: p, e1, e2, the offset and q stored as floats, each dot product summed x, y, then z (det, u and
// v - THUG2 sums det z, x, y, u z, y, x, v z, x, y) and the distance's dot by THUG.exe 0x00402110, y, x, then z
// (THUG2: z, y, x), times 1 / det stored as a float. At the 24-bit precision both games' x87 ran at
// (base/maths/fpu_precision.h) a sum's order decides its last bit: the hit point along a long feeler comes out a float
// step or so apart.
constexpr double kThug1BoundSlack = 1.0000099999997474; // 0x0062E2F8 (a double)

bool thug1_ray_hits_triangle(const maths::Vec4& start, const maths::Vec4& direction, const maths::Vec4& v0,
                             const maths::Vec4& v1, const maths::Vec4& v2, float* hit_distance)
{
    using maths::X87;
    const float e1x = get_difference(v1.x, v0.x);
    const float e1y = get_difference(v1.y, v0.y);
    const float e1z = get_difference(v1.z, v0.z);
    const float e2x = get_difference(v2.x, v0.x);
    const float e2y = get_difference(v2.y, v0.y);
    const float e2z = get_difference(v2.z, v0.z);
    // p = direction x e2 (0x00415CD0-0x00415D0A)
    const auto px = static_cast<float>((X87(e2z) * direction.y) - (X87(e2y) * direction.z));
    const auto py = static_cast<float>((X87(e2x) * direction.z) - (X87(e2z) * direction.x));
    const auto pz = static_cast<float>((X87(e2y) * direction.x) - (X87(e2x) * direction.y));
    const auto det = static_cast<float>(((X87(px) * e1x) + (X87(py) * e1y)) + (X87(pz) * e1z));
    if (det < kMinDeterminant) { // (NaN passes)
        return false;
    }
    const auto bound = static_cast<float>(X87(det) * kThug1BoundSlack);
    const float sx = get_difference(start.x, v0.x);
    const float sy = get_difference(start.y, v0.y);
    const float sz = get_difference(start.z, v0.z);
    const auto u = static_cast<float>(((X87(px) * sx) + (X87(py) * sy)) + (X87(pz) * sz));
    if (u < 0.0F || bound < u) {
        return false;
    }
    // q = offset x e1 (0x004038A0)
    const maths::Vec4 q = maths::cross_vec({.x = sx, .y = sy, .z = sz, .w = 0.0F}, {.x = e1x, .y = e1y, .z = e1z, .w = 0.0F});
    const auto v = static_cast<float>(((X87(direction.x) * q.x) + (X87(direction.y) * q.y)) + (X87(q.z) * direction.z));
    if (v < 0.0F || X87(bound) < (X87(v) + u)) {
        return false;
    }
    const auto along_dot = static_cast<float>(((X87(e2y) * q.y) + (X87(e2x) * q.x)) + (X87(e2z) * q.z));
    const auto inverse = static_cast<float>(1.0 / X87(det));
    const auto along = static_cast<float>(X87(along_dot) * inverse);
    *hit_distance = along;
    return along <= 1.0F && !(along < 0.0F);
}

} // namespace

// 0x0040B420 (NaN in the determinant or the first barycentric coordinate doesn't rule a hit out by itself)
bool ray_hits_triangle(const maths::Vec4& start, const maths::Vec4& direction, const maths::Vec4& v0,
                       const maths::Vec4& v1, const maths::Vec4& v2, float* hit_distance)
{
    if (collision_maths() == CollisionMaths::kRenderWare) { // (not original: round PHYS7)
        return renderware_ray_hits_triangle(start, direction, v0, v1, v2, hit_distance);
    }
    if (collision_maths() == CollisionMaths::kThug1) { // (not original: round TWIN14)
        return thug1_ray_hits_triangle(start, direction, v0, v1, v2, hit_distance);
    }
    const maths::Vec4 leg_alpha{.x = get_difference(v1.x, v0.x), .y = get_difference(v1.y, v0.y), .z = get_difference(v1.z, v0.z),
                                .w = get_difference(v1.w, v0.w)};
    const float e2x = get_difference(v2.x, v0.x);
    const float e2y = get_difference(v2.y, v0.y);
    const float e2z = get_difference(v2.z, v0.z);
    // p = direction x edge2
    const maths::X87 px = (maths::X87(e2z) * direction.y) - (maths::X87(e2y) * direction.z);
    const maths::X87 py = (maths::X87(e2x) * direction.z) - (maths::X87(e2z) * direction.x);
    const maths::X87 pz = (maths::X87(e2y) * direction.x) - (maths::X87(e2x) * direction.y);
    const maths::X87 determinant = ((leg_alpha.z * pz) + (px * leg_alpha.x)) + (py * leg_alpha.y);
    if (determinant < kMinDeterminant) {
        return false;
    }
    auto det = static_cast<float>(determinant);
    auto bound = static_cast<float>(maths::X87(det) * kBoundSlack);
    const maths::Vec4 offset{.x = get_difference(start.x, v0.x), .y = get_difference(start.y, v0.y),
                             .z = get_difference(start.z, v0.z), .w = get_difference(start.w, v0.w)};
    auto u = static_cast<float>(((offset.z * pz) + (offset.y * py)) + (offset.x * px));
    if (u < 0.0F || u > bound) {
        return false;
    }
    const maths::Vec4 cross = maths::cross_vec(offset, leg_alpha);
    const maths::X87 v = ((maths::X87(cross.z) * direction.z) + (maths::X87(cross.x) * direction.x)) +
                     (maths::X87(cross.y) * direction.y);
    if (v < 0.0 || u + v > bound) {
        return false;
    }
    const maths::X87 along = (maths::X87(1.0) / det) * (((maths::X87(cross.z) * e2z) + (maths::X87(cross.y) * e2y)) +
                                        (maths::X87(cross.x) * e2x));
    *hit_distance = static_cast<float>(along);
    return along <= 1.0 && !(along < 0.0);
}

// 0x0040B610
bool line_hits_sphere(const maths::Vec4& start, const maths::Vec4& base, const CollSphere& sphere,
                      const maths::Vec4& end, float* hit_distance, float limit)
{
    const maths::X87 dx = maths::X87(end.x) - base.x;
    const maths::X87 dy = maths::X87(end.y) - base.y;
    const maths::X87 dz = maths::X87(end.z) - base.z;
    const float mx = get_difference(sphere.centre.x, start.x);
    const float my = get_difference(sphere.centre.y, start.y);
    const float mz = get_difference(sphere.centre.z, start.z);
    // the line's distance from the centre, squared, times its length squared: |m x d|^2
    const maths::X87 cx = (my * dz) - (mz * dy);
    const maths::X87 cy = (mz * dx) - (dz * mx);
    const maths::X87 cz = (mx * dy) - (my * dx);
    auto radius2 = static_cast<float>(maths::X87(sphere.radius) * sphere.radius);
    auto length2 = static_cast<float>(((dz * dz) + (dx * dx)) + (dy * dy));
    const maths::X87 crossed2 = ((cz * cz) + (cy * cy)) + (cx * cx);
    if (maths::X87(length2) * radius2 < crossed2) {
        return false;
    }
    const maths::X87 coef_b = ((mz * dz) + (my * dy)) + (mx * dx);
    const maths::X87 coef_c =
        (((maths::X87(mz) * mz) + (maths::X87(my) * my)) + (maths::X87(mx) * mx)) - radius2;
    const maths::X87 inverse = 1.0 / maths::x87fn::sqrt(maths::x87fn::fabs((coef_b * coef_b) - (coef_c * length2)));
    const maths::X87 along = (inverse * coef_c) / (1.0 - (inverse * coef_b));
    *hit_distance = static_cast<float>(along);
    return !(along > limit);
}

// 0x0040B750 (the first sign test uses the denominator before it's rounded to a float, the rest after)
bool segments_cross_2d(Ray2 a, Ray2 b, float* along_first)
{
    const auto bx = b.x;
    const auto by = b.y;
    const auto bdx = b.dx;
    const auto bdy = b.dy;
    const auto ax = a.x;
    const auto ay = a.y;
    const auto adx = a.dx;
    const auto ady = a.dy;
    const maths::X87 dx = maths::X87(ax) - bx;
    const maths::X87 dy = maths::X87(ay) - by;
    auto numerator = static_cast<float>((bdx * dy) - (dx * bdy));
    auto u_numerator = static_cast<float>((dy * adx) - (dx * ady));
    const maths::X87 denominator_exact = (maths::X87(adx) * bdy) - (maths::X87(ady) * bdx);
    auto denominator = static_cast<float>(denominator_exact);
    // each numerator between 0 and the denominator, whichever its sign (NaN passes)
    auto within = [](float numerator, float den, bool positive) {
        if (positive) {
            return !(numerator < 0.0F) && !(numerator > den);
        }
        return !(numerator > 0.0F) && !(numerator < den);
    };
    if (!within(numerator, denominator, denominator_exact > 0.0)) {
        return false;
    }
    if (!within(u_numerator, denominator, denominator > 0.0F)) {
        return false;
    }
    *along_first = maths::x87fn::fabs(denominator) < kParallel ? 0.0F : numerator / denominator;
    return true;
}

namespace {

// "less" as most of point_triangle_distance_squared's tests read the flags: NaN counts as less.
bool below(maths::X87 x, maths::X87 y) { return !(x >= y); }

// point_triangle_distance_squared's quadratic (a = |e0|^2, b = e0.e1, c = |e1|^2, d = e0.D, e = e1.D, f = |D|^2), its
// region parameters, and the nearest point's (s, t) with the distance squared there - found region by region.
struct TriangleQuadratic {
    float dot_a{};
    float dot_b{};
    float dot_c{};
    float dot_d{};
    float dot_e{};
    maths::X87 dot_f{};
    float det{};
    float param_s{};
    maths::X87 param_t{};
    float so = 0.0F;
    float to = 0.0F;
    maths::X87 result = 0.0; // (dot_f until a region sets it)

    // the endings the regions share
    void at_v1() // s = 1, t = 0
    {
        so = 1.0F;
        to = 0.0F;
        result = ((kCrossTermFactor * dot_d) + dot_f) + dot_a;
    }
    void at_v2() // s = 0, t = 1
    {
        so = 0.0F;
        to = 1.0F;
        result = ((kCrossTermFactor * dot_e) + dot_f) + dot_c;
    }
    void along_edge0() // t = 0, s = -d / a
    {
        const maths::X87 quotient = -(maths::X87(dot_d) / dot_a);
        so = static_cast<float>(quotient);
        result = dot_f + (quotient * dot_d);
    }
    void along_edge1() // s = 0, t = -e / c
    {
        const maths::X87 quotient = -(maths::X87(dot_e) / dot_c);
        to = static_cast<float>(quotient);
        result = dot_f + (quotient * dot_e);
    }
    // the general quadratic at (so, to) - its first t term from `t_term`, which is to or the unrounded 1 - so
    void general(maths::X87 t_term)
    {
        const maths::X87 first = (((t_term * dot_c) + (maths::X87(so) * dot_b)) + (2.0 * dot_e)) * to;
        const maths::X87 second =
            (((maths::X87(to) * dot_b) + (maths::X87(so) * dot_a)) + (2.0 * dot_d)) * so;
        result = dot_f + (first + second);
    }
    [[nodiscard]] maths::X87 denominator() const
    {
        return (maths::X87(dot_a) - (kCrossTermFactor * dot_b)) + dot_c;
    }

    // s + t <= det: regions 4, 3, 5 and 0 (inside).
    void in_front_regions()
    {
        if (param_s < 0.0F) {
            if (param_t < 0.0) { // region 4
                if (dot_d < 0.0F) {
                    to = 0.0F;
                    if (below(-dot_d, dot_a)) {
                        along_edge0();
                    } else {
                        at_v1();
                    }
                } else {
                    so = 0.0F;
                    if (!below(dot_e, 0.0)) {
                        to = 0.0F;
                    } else if (below(-dot_e, dot_c)) {
                        along_edge1();
                    } else {
                        at_v2();
                    }
                }
            } else { // region 3 (e not negated: the original's slip)
                so = 0.0F;
                if (!below(dot_e, 0.0)) {
                    to = 0.0F;
                } else if (below(dot_e, dot_c)) {
                    along_edge1();
                } else {
                    at_v2();
                }
            }
        } else if (param_t < 0.0) { // region 5
            to = 0.0F;
            if (!below(dot_d, 0.0)) {
                so = 0.0F;
            } else if (below(-dot_d, dot_a)) {
                along_edge0();
            } else {
                at_v1();
            }
        } else { // region 0: inside
            const maths::X87 inverse = 1.0 / det;
            so = static_cast<float>(param_s * inverse);
            to = static_cast<float>(param_t * inverse);
            general(to);
        }
    }
    // region 2
    void region2()
    {
        auto near0 = static_cast<float>(maths::X87(dot_d) + dot_b);
        const maths::X87 close_a = maths::X87(dot_e) + dot_c;
        if (close_a > near0) {
            const maths::X87 numerator = close_a - near0;
            const maths::X87 den = denominator();
            if (below(numerator, den)) {
                so = static_cast<float>(numerator / den);
                const maths::X87 rest = 1.0 - so;
                to = static_cast<float>(rest);
                general(rest);
            } else {
                at_v1();
            }
        } else {
            so = 0.0F;
            if (close_a <= 0.0) {
                at_v2();
            } else if (below(dot_e, 0.0)) {
                along_edge1();
            } else {
                to = 0.0F;
            }
        }
    }
    // region 6
    void region6()
    {
        auto near0 = static_cast<float>(maths::X87(dot_e) + dot_b);
        const maths::X87 close_a = maths::X87(dot_d) + dot_a;
        if (close_a > near0) {
            const maths::X87 numerator = close_a - near0;
            const maths::X87 den = denominator();
            if (below(numerator, den)) {
                to = static_cast<float>(numerator / den);
                so = static_cast<float>(1.0 - to);
                general(to);
            } else {
                at_v2();
            }
        } else {
            to = 0.0F;
            if (close_a <= 0.0) {
                at_v1();
            } else if (below(dot_d, 0.0)) {
                along_edge0();
            } else {
                so = 0.0F;
            }
        }
    }
    // region 1
    void region1()
    {
        const maths::X87 numerator = ((maths::X87(dot_e) + dot_c) - dot_b) - dot_d;
        auto numerator_rounded = static_cast<float>(numerator);
        if (numerator <= 0.0) {
            at_v2();
        } else if (below(numerator_rounded, denominator())) {
            so = static_cast<float>(numerator_rounded / denominator());
            const maths::X87 rest = 1.0 - so;
            to = static_cast<float>(rest);
            general(rest);
        } else {
            at_v1();
        }
    }
};

} // namespace

// 0x0040B860 (a = |e0|^2, b = e0.e1, c = |e1|^2, d = e0.D, e = e1.D, f = |D|^2 with e0 = v1 - v0, e1 = v2 - v0,
// D = v0 - point; rounded where the original's x87 code stores, a few terms kept unrounded as it keeps them)
maths::X87 point_triangle_distance_squared(const maths::Vec4& point, const maths::Vec4& v0, const maths::Vec4& v1,
                                       const maths::Vec4& v2, TriangleNearest nearest)
{
    auto* const out = nearest.out;
    auto* const t_out = nearest.t_out_;
    const maths::X87 dx = maths::X87(v0.x) - point.x;
    const maths::X87 dy = maths::X87(v0.y) - point.y;
    const maths::X87 dz = maths::X87(v0.z) - point.z;
    const maths::X87 e0x_exact = maths::X87(v1.x) - v0.x;
    const maths::X87 e0y_exact = maths::X87(v1.y) - v0.y;
    const maths::X87 e0z_exact = maths::X87(v1.z) - v0.z;
    auto e0x = static_cast<float>(e0x_exact);
    auto e0y = static_cast<float>(e0y_exact);
    auto e0z = static_cast<float>(e0z_exact);
    const maths::X87 e1x_exact = maths::X87(v2.x) - v0.x;
    auto e1x = static_cast<float>(e1x_exact);
    const float e1y = get_difference(v2.y, v0.y);
    const float e1z = get_difference(v2.z, v0.z);
    auto dot_a = static_cast<float>(((e0z_exact * e0z) + (e0y_exact * e0y_exact)) + (maths::X87(e0x) * e0x));
    auto dot_b =
        static_cast<float>(((maths::X87(e0z) * e1z) + (maths::X87(e0y) * e1y)) + (e0x * e1x_exact));
    auto dot_c = static_cast<float>(((maths::X87(e1z) * e1z) + (maths::X87(e1y) * e1y)) +
                                    (maths::X87(e1x) * e1x));
    auto dot_d = static_cast<float>(((e0z * dz) + (e0y_exact * dy)) + (e0x * dx));
    auto dot_e = static_cast<float>(((e1z * dz) + (e1y * dy)) + (e1x * dx));
    const maths::X87 dot_f = ((dx * dx) + (dz * dz)) + (dy * dy);
    auto det =
        static_cast<float>(maths::x87fn::fabs((maths::X87(dot_c) * dot_a) - (maths::X87(dot_b) * dot_b)));
    auto param_s = static_cast<float>((maths::X87(dot_e) * dot_b) - (maths::X87(dot_d) * dot_c));
    const maths::X87 param_t = (maths::X87(dot_d) * dot_b) - (maths::X87(dot_e) * dot_a);

    TriangleQuadratic quadratic{.dot_a = dot_a,
                                .dot_b = dot_b,
                                .dot_c = dot_c,
                                .dot_d = dot_d,
                                .dot_e = dot_e,
                                .dot_f = dot_f,
                                .det = det,
                                .param_s = param_s,
                                .param_t = param_t,
                                .result = dot_f};
    if (param_s + param_t <= det) {
        quadratic.in_front_regions();
    } else if (param_s < 0.0F) { // region 2
        quadratic.region2();
    } else if (param_t < 0.0) { // region 6
        quadratic.region6();
    } else { // region 1
        quadratic.region1();
    }
    if (out) {
        *out = quadratic.so;
    }
    if (t_out) {
        *t_out = quadratic.to;
    }
    return maths::x87fn::fabs(quadratic.result);
}

namespace {

// segment_triangle_distance_squared's search: the segment, its start and the triangle, where the results go; the
// nearest point so far - along the segment, (s, t) on the triangle - and its squared distance.
struct SegmentTriangleSearch {
    maths::Seg segment{};
    maths::Vec4 start{};
    maths::Vec4 v0{};
    maths::Vec4 v1{};
    maths::Vec4 v2{};
    float* out{};
    float* t_out{};
    float* along_out{};
    float along = 0.0F;
    float param_s = 0.0F;
    float param_t = 0.0F;
    float best = 0.0F;

    [[nodiscard]] maths::X87 finish(maths::X87 result) const
    {
        if (along_out) {
            *along_out = along;
        }
        if (out) {
            *out = param_s;
        }
        if (t_out) {
            *t_out = param_t;
        }
        return result;
    }
    // The segment against one triangle edge, and against the triangle from one of its ends.
    [[nodiscard]] maths::X87 edge(const maths::Vec4& a, const maths::Vec4& b, float* segment_t, float* edge_t) const
    {
        return segment.distance_sqr_to_line(maths::Seg(a, b), segment_t, edge_t);
    }
    [[nodiscard]] maths::X87 from_point(const maths::Vec4& point, float* point_s, float* point_t) const
    {
        return point_triangle_distance_squared(point, v0, v1, v2, {.out = point_s, .t_out_ = point_t});
    }
    // A later edge, compared unrounded with the best so far: v0 v1 (s along it), v0 v2 (t) or v1 v2 (w: s = 1 - w,
    // t = w).
    void try_edge01()
    {
        float segment_t = 0.0F;
        float edge_t = 0.0F;
        const maths::X87 distance = edge(v0, v1, &segment_t, &edge_t);
        if (distance < best) {
            best = static_cast<float>(distance);
            along = segment_t;
            param_s = edge_t;
            param_t = 0.0F;
        }
    }
    void try_edge02()
    {
        float segment_t = 0.0F;
        float edge_t = 0.0F;
        const maths::X87 distance = edge(v0, v2, &segment_t, &edge_t);
        if (distance < best) {
            best = static_cast<float>(distance);
            along = segment_t;
            param_s = 0.0F;
            param_t = edge_t;
        }
    }
    void try_edge12()
    {
        float segment_t = 0.0F;
        float edge_t = 0.0F;
        const maths::X87 distance = edge(v1, v2, &segment_t, &edge_t);
        auto rest = static_cast<float>(1.0 - edge_t);
        if (distance < best) {
            best = static_cast<float>(distance);
            along = segment_t;
            param_s = rest;
            param_t = edge_t;
        }
    }
    // Last, one of the segment's ends (rounded before it's compared), and the result.
    maths::X87 finish_with_end(bool at_end)
    {
        const maths::Vec4 point = at_end ? segment.end : segment.start;
        float point_s = 0.0F;
        float point_t = 0.0F;
        auto distance = static_cast<float>(from_point(point, &point_s, &point_t));
        if (distance < best) {
            along = at_end ? 1.0F : 0.0F;
            param_s = point_s;
            param_t = point_t;
            return finish(distance);
        }
        return finish(best);
    }

    // A segment (nearly) parallel to the triangle: the nearest of the edges and the segment's ends.
    maths::X87 search_parallel()
    {
        best = static_cast<float>(edge(v0, v1, &along, &param_s));
        param_t = 0.0F;
        try_edge02();
        try_edge12();
        float point_s = 0.0F;
        float point_t = 0.0F;
        const maths::X87 distance = from_point(start, &point_s, &point_t);
        if (distance < best) {
            best = static_cast<float>(distance);
            along = 0.0F;
            param_s = point_s;
            param_t = point_t;
        }
        return finish_with_end(true);
    }
    // The crossing is off the segment: the nearer of the nearest edges and the segment's end.
    maths::X87 search_off_segment(bool beyond_edge12, bool below_edge02, bool below_edge01)
    {
        const bool at_end = !(along < 0.0F);
        if (!beyond_edge12) {
            if (below_edge02) {
                best = static_cast<float>(edge(v0, v2, &along, &param_t));
                param_s = 0.0F;
                if (below_edge01) {
                    try_edge01();
                }
            } else if (below_edge01) {
                best = static_cast<float>(edge(v0, v1, &along, &param_s));
                param_t = 0.0F;
            } else {
                const maths::X87 distance = from_point(at_end ? segment.end : start, &param_s, &param_t);
                along = at_end ? 1.0F : 0.0F;
                return finish(distance);
            }
        } else if (below_edge02) {
            best = static_cast<float>(edge(v0, v2, &along, &param_t));
            param_s = 0.0F;
            try_edge12();
        } else if (below_edge01) {
            best = static_cast<float>(edge(v0, v1, &along, &param_s));
            param_t = 0.0F;
            try_edge12();
        } else {
            best = static_cast<float>(edge(v1, v2, &along, &param_t));
            param_s = static_cast<float>(1.0 - param_t);
        }
        return finish_with_end(at_end);
    }
    // The crossing is on the segment: the nearest edges (rounded before they're compared).
    maths::X87 search_on_segment(bool beyond_edge12, bool below_edge02, bool below_edge01)
    {
        if (!beyond_edge12) {
            if (below_edge02) {
                if (!below_edge01) {
                    const maths::X87 distance = edge(v0, v2, &along, &param_t);
                    param_s = 0.0F;
                    return finish(distance);
                }
                best = static_cast<float>(edge(v0, v2, &along, &param_t));
                param_s = 0.0F;
                float segment_t = 0.0F;
                float edge_t = 0.0F;
                auto distance = static_cast<float>(edge(v0, v1, &segment_t, &edge_t));
                if (distance < best) {
                    along = segment_t;
                    param_s = edge_t;
                    param_t = 0.0F;
                    return finish(distance);
                }
                return finish(best);
            }
            if (below_edge01) {
                const maths::X87 distance = edge(v0, v1, &along, &param_s);
                param_t = 0.0F;
                return finish(distance);
            }
            debug::printf("uh oh...\n");
            return finish(0.0F);
        }
        if (!below_edge02 && !below_edge01) {
            const maths::X87 distance = edge(v1, v2, &along, &param_t);
            param_s = static_cast<float>(1.0 - param_t);
            return finish(distance);
        }
        if (below_edge02) {
            best = static_cast<float>(edge(v0, v2, &along, &param_t));
            param_s = 0.0F;
        } else {
            best = static_cast<float>(edge(v0, v1, &along, &param_s));
            param_t = 0.0F;
        }
        float segment_t = 0.0F;
        float edge_t = 0.0F;
        auto distance = static_cast<float>(edge(v1, v2, &segment_t, &edge_t));
        auto rest = static_cast<float>(1.0 - edge_t);
        if (distance < best) {
            along = segment_t;
            param_s = rest;
            param_t = edge_t;
            return finish(distance);
        }
        return finish(best);
    }
};

} // namespace

// 0x0040BDC0 (with e1 = v1 - v0, e2 = v2 - v0, d = end - start, D = v0 - start: the 3x3 system for the segment's
// t and the triangle's s, t solved by Cramer's rule; rounded where the original's x87 code stores)
maths::X87 segment_triangle_distance_squared(const maths::Seg& segment, const maths::Vec4& /*normal*/,
                                         const maths::Vec4& v0, const maths::Vec4& v1, const maths::Vec4& v2,
                                         SegmentNearest nearest)
{
    auto* const out = nearest.out;
    auto* const t_out = nearest.t_out_;
    auto* const along_out = nearest.along_out_;
    const maths::Vec4& start = segment.start;
    const maths::X87 rel_x = maths::X87(v0.x) - start.x;
    const maths::X87 rel_y = maths::X87(v0.y) - start.y;
    const maths::X87 rel_z = maths::X87(v0.z) - start.z;
    const float dx = get_difference(segment.end.x, start.x);
    const float dy = get_difference(segment.end.y, start.y);
    const float dz = get_difference(segment.end.z, start.z);
    const float e1x = get_difference(v1.x, v0.x);
    const float e1y = get_difference(v1.y, v0.y);
    const float e1z = get_difference(v1.z, v0.z);
    const float e2x = get_difference(v2.x, v0.x);
    const float e2y = get_difference(v2.y, v0.y);
    const float e2z = get_difference(v2.z, v0.z);
    auto product = [](float a, float b) { return maths::X87(a) * b; };

    const auto dd = static_cast<float>((product(dz, dz) + product(dy, dy)) + product(dx, dx));
    const auto de1 = static_cast<float>((product(e1z, -dz) + product(e1y, -dy)) + product(-dx, e1x)); // -(d.e1)
    const auto de2 = static_cast<float>((product(e2y, -dy) + product(-dx, e2x)) + product(-dz, e2z)); // -(d.e2)
    const auto e1e1 = static_cast<float>((product(e1z, e1z) + product(e1y, e1y)) + product(e1x, e1x));
    const auto e1e2 = static_cast<float>((product(e1z, e2z) + product(e2y, e1y)) + product(e2x, e1x));
    const auto e2e2 = static_cast<float>((product(e2y, e2y) + product(e2x, e2x)) + product(e2z, e2z));
    const auto d_d = static_cast<float>(((dz * -rel_z) + (dy * -rel_y)) + (-rel_x * dx)); // -(d.D)
    const auto e_1d = static_cast<float>(((e1z * rel_z) + (e1y * rel_y)) + (e1x * rel_x));
    const auto e_2d = static_cast<float>(((rel_z * e2z) + (e2y * rel_y)) + (e2x * rel_x));

    // The triangle's normal (unnormalised), to tell a segment (nearly) parallel to it.
    const maths::X87 nx = product(e2y, e1z) - product(e1y, e2z);
    const maths::X87 ny = product(e1x, e2z) - product(e1z, e2x);
    const maths::X87 nz = product(e1y, e2x) - product(e2y, e1x);
    const maths::X87 dn = ((dz * nz) + (dy * ny)) + (nx * dx);
    const bool parallel = !(((((nx * nx) + (nz * nz)) + (ny * ny)) * dd) * kParallelSegment <= dn * dn);

    SegmentTriangleSearch search{.segment = segment,
                                 .start = start,
                                 .v0 = v0,
                                 .v1 = v1,
                                 .v2 = v2,
                                 .out = out,
                                 .t_out = t_out,
                                 .along_out = along_out};
    if (parallel) {
        return search.search_parallel();
    }

    // Where the segment's line crosses the triangle's plane.
    const maths::X87 cofactor11 = (maths::X87(e2e2) * e1e1) - (maths::X87(e1e2) * e1e2);
    const auto cofactor12 = static_cast<float>(product(e1e2, de2) - product(e2e2, de1));
    const auto cofactor13 = static_cast<float>(product(e1e2, de1) - product(e1e1, de2));
    const auto cofactor23 = static_cast<float>(product(de2, de1) - product(e1e2, dd));
    const maths::X87 inverse = 1.0 / ((product(cofactor13, de2) + product(cofactor12, de1)) + (cofactor11 * dd));
    const auto rhs_d = static_cast<float>(-(d_d * inverse));
    const auto rhs1 = static_cast<float>(-(e_1d * inverse));
    const maths::X87 rhs2_exact = -(inverse * e_2d);
    const auto rhs2 = static_cast<float>(rhs2_exact);
    search.along = static_cast<float>(((rhs2_exact * cofactor13) + product(rhs1, cofactor12)) + (rhs_d * cofactor11));
    const maths::X87 exact =
        (((product(e2e2, dd) - product(de2, de2)) * rhs1) + product(rhs2, cofactor23)) + product(rhs_d, cofactor12);
    search.param_s = static_cast<float>(exact);
    search.param_t = static_cast<float>((((product(e1e1, dd) - product(de1, de1)) * rhs2) + product(rhs1, cofactor23)) +
                                        product(rhs_d, cofactor13));

    const bool beyond_edge12 = !(search.param_t + exact <= 1.0);
    const bool below_edge02 = exact < 0.0; // (s < 0: on v0 v2's far side)
    const bool below_edge01 = search.param_t < 0.0F;

    if (search.along < 0.0F || !(search.along <= 1.0F)) {
        return search.search_off_segment(beyond_edge12, below_edge02, below_edge01);
    }
    return search.search_on_segment(beyond_edge12, below_edge02, below_edge01);
}

// 0x0040D370 (P's side tests use its line values unrounded, Q's rounded to floats; each pair of sides' direction
// test the first time unrounded, the second time rounded - as the original's x87 code keeps them)
bool rect_hits_triangle(const CollRect& rect, const maths::Vec4& v0, const maths::Vec4& v1, const maths::Vec4& v2,
                        std::span<maths::Vec4, 2> points, std::span<int, 2> kinds)
{
    const maths::Vec4& origin = rect.origin;
    const maths::Vec4& side_a = rect.side_a_;
    const maths::Vec4& side_b = rect.side_b_;
    // the rect's plane: n = a x b, and the triangle's corners' distances from it
    auto nx =
        static_cast<float>((maths::X87(side_b.z) * side_a.y) - (maths::X87(side_b.y) * side_a.z));
    auto ny =
        static_cast<float>((maths::X87(side_a.z) * side_b.x) - (maths::X87(side_b.z) * side_a.x));
    auto nz =
        static_cast<float>((maths::X87(side_b.y) * side_a.x) - (maths::X87(side_a.y) * side_b.x));
    const maths::X87 plane_offset = -(((maths::X87(ny) * origin.y) + (maths::X87(nz) * origin.z)) +
                                  (maths::X87(nx) * origin.x));
    auto d0 = static_cast<float>(
        (((maths::X87(nz) * v0.z) + (maths::X87(ny) * v0.y)) + (maths::X87(nx) * v0.x)) +
        plane_offset);
    auto d1 = static_cast<float>(
        (((maths::X87(nx) * v1.x) + (maths::X87(ny) * v1.y)) + (maths::X87(nz) * v1.z)) +
        plane_offset);
    auto d2 = static_cast<float>(
        (((maths::X87(nx) * v2.x) + (maths::X87(nz) * v2.z)) + (maths::X87(ny) * v2.y)) +
        plane_offset);
    if (d0 > 0.0F && d1 > 0.0F && d2 > 0.0F) {
        return false;
    }
    if (d0 < 0.0F && d1 < 0.0F && d2 < 0.0F) {
        return false;
    }
    d0 = snap_to_plane(d0);
    d1 = snap_to_plane(d1);
    d2 = snap_to_plane(d2);

    // the segment P Q where the plane cuts the triangle
    maths::Vec4 first_cut{};
    maths::Vec4 second_cut{};
    int p_kind = 0;
    int q_kind = 0;
    if ((d0 <= 0.0F && d1 >= 0.0F) || (d0 >= 0.0F && d1 <= 0.0F)) {
        p_kind = 1;
        first_cut = edge_crossing(v0, v1, d0, d1);
        if ((d1 <= 0.0F && d2 >= 0.0F) || (d1 >= 0.0F && d2 <= 0.0F)) {
            q_kind = 2;
            second_cut = edge_crossing_scaled(v1, v2, d1, d2);
        } else {
            q_kind = 3;
            second_cut = edge_crossing_scaled(v2, v0, d2, d0);
        }
    } else {
        p_kind = 2;
        first_cut = edge_crossing(v1, v2, d1, d2);
        q_kind = 3;
        second_cut = edge_crossing(v0, v2, d0, d2);
    }

    // in the plane the normal is largest across
    const float ax = maths::x87fn::fabs(nx);
    const float ay = maths::x87fn::fabs(ny);
    const float az = maths::x87fn::fabs(nz);
    int axis_i = 1;
    int axis_j = 2;
    if (ax < az && ay < az) {
        axis_i = 0;
        axis_j = 1;
    } else if (ax < ay && az < ay) {
        axis_i = 0;
        axis_j = 2;
    }
    const float o1 = get_component(origin, axis_i);
    const float o2 = get_component(origin, axis_j);
    const float a1 = get_component(side_a, axis_i);
    const float a2 = get_component(side_a, axis_j);
    const float b1 = get_component(side_b, axis_i);
    const float b2 = get_component(side_b, axis_j);
    const float p1 = get_component(first_cut, axis_i);
    const float p2 = get_component(first_cut, axis_j);
    const float q1 = get_component(second_cut, axis_i);
    const float q2 = get_component(second_cut, axis_j);

    // each end against the sides' lines: side 0 (o along a), side 1 (o + b along a) ...
    const float neg_a1 = -a1;
    auto c0 = static_cast<float>((maths::X87(a1) * o2) - (maths::X87(a2) * o1));
    const maths::X87 p_along_a = (maths::X87(neg_a1) * p2) + (maths::X87(a2) * p1);
    const maths::X87 q_along_a = (maths::X87(neg_a1) * q2) + (maths::X87(q1) * a2);
    auto q_along_af = static_cast<float>(q_along_a);
    const maths::X87 b_side = (maths::X87(neg_a1) * b2) + (maths::X87(b1) * a2);
    auto b_sidef = static_cast<float>(b_side);
    const bool p_in0 = get_inside(b_side > 0.0, c0 + p_along_a);
    const bool q_in0 = get_inside(b_side > 0.0, static_cast<float>(q_along_a + c0));
    if (!p_in0 && !q_in0) {
        return false;
    }
    const float far2 = b2 + o2;
    const float far1 = b1 + o1;
    auto c1 = static_cast<float>((maths::X87(far2) * a1) - (maths::X87(far1) * a2));
    const bool p_in1 = b_sidef < 0.0F ? p_along_a + c1 >= 0.0 : p_along_a + c1 <= 0.0;
    const float q_end1 = q_along_af + c1;
    const bool quat_src_a = b_sidef < 0.0F ? q_end1 >= 0.0F : q_end1 <= 0.0F;
    if (!p_in1 && !quat_src_a) {
        return false;
    }
    // ... side 2 (o along b), side 3 (o + a along b)
    const float neg_b1 = -b1;
    auto c2 = static_cast<float>((maths::X87(b1) * o2) - (maths::X87(b2) * o1));
    const maths::X87 p_along_b = (maths::X87(neg_b1) * p2) + (maths::X87(p1) * b2);
    const maths::X87 q_along_b = (maths::X87(neg_b1) * q2) + (maths::X87(q1) * b2);
    auto q_along_bf = static_cast<float>(q_along_b);
    const maths::X87 a_side = (maths::X87(neg_b1) * a2) + (maths::X87(b2) * a1);
    auto a_sidef = static_cast<float>(a_side);
    const bool p_in2 = get_inside(a_side > 0.0, c2 + p_along_b);
    const bool quat_src_b = get_inside(a_side > 0.0, static_cast<float>(q_along_b + c2));
    if (!p_in2 && !quat_src_b) {
        return false;
    }
    const float far4 = a2 + o2;
    const float far3 = a1 + o1;
    auto c3 = static_cast<float>((maths::X87(far4) * b1) - (maths::X87(far3) * b2));
    const bool p_in3 = a_sidef < 0.0F ? p_along_b + c3 >= 0.0 : p_along_b + c3 <= 0.0;
    const float q_end3 = q_along_bf + c3;
    const bool q_in3 = a_sidef < 0.0F ? q_end3 >= 0.0F : q_end3 <= 0.0F;
    if (!p_in3 && !q_in3) {
        return false;
    }

    // the ends inside the rect, then the sides crossing P Q
    int found = 0;
    const bool p_inside = p_in0 && p_in1 && p_in2 && p_in3;
    const bool q_inside = q_in0 && quat_src_a && quat_src_b && q_in3;
    if (p_inside) {
        core::at(points, 0) = first_cut;
        core::at(kinds, 0) = p_kind;
        if (q_inside) {
            core::at(points, 1) = second_cut;
            core::at(kinds, 1) = q_kind;
            return true;
        }
        found = 1;
    } else if (q_inside) {
        core::at(points, 0) = second_cut;
        core::at(kinds, 0) = q_kind;
        found = 1;
    }
    const float dq1 = q1 - p1;
    const float dq2 = q2 - p2;
    float param_s = 0.0F;
    auto take = [&](const maths::Vec4& point) { // (true: that was the second)
        core::at(points, found) = point;
        core::at(kinds, found) = 0;
        const bool second = found == 1;
        found = 1;
        return second;
    };
    if (segments_cross_2d({.x = o1, .y = o2, .dx = a1, .dy = a2}, {.x = p1, .y = p2, .dx = dq1, .dy = dq2}, &param_s)) {
        maths::Vec4 point{
            .x = param_s * side_a.x, .y = param_s * side_a.y, .z = param_s * side_a.z, .w = param_s * side_a.w};
        point = {.x = origin.x + point.x, .y = point.y + origin.y, .z = point.z + origin.z, .w = origin.w + point.w};
        if (take(point)) {
            return true;
        }
    }
    if (segments_cross_2d({.x = far1, .y = far2, .dx = a1, .dy = a2}, {.x = p1, .y = p2, .dx = dq1, .dy = dq2},
                          &param_s)) {
        maths::Vec4 point{
            .x = param_s * side_a.x, .y = param_s * side_a.y, .z = param_s * side_a.z, .w = param_s * side_a.w};
        point = {.x = origin.x + point.x, .y = point.y + origin.y, .z = point.z + origin.z, .w = origin.w + point.w};
        point = {.x = side_b.x + point.x, .y = side_b.y + point.y, .z = side_b.z + point.z, .w = side_b.w + point.w};
        if (take(point)) {
            return true;
        }
    }
    if (segments_cross_2d({.x = o1, .y = o2, .dx = b1, .dy = b2}, {.x = p1, .y = p2, .dx = dq1, .dy = dq2}, &param_s)) {
        maths::Vec4 point = side_b;
        point *= param_s;
        point += origin;
        if (take(point)) {
            return true;
        }
    }
    // (the last side only counts as the second point)
    if (!segments_cross_2d({.x = far3, .y = far4, .dx = b1, .dy = b2}, {.x = p1, .y = p2, .dx = dq1, .dy = dq2},
                           &param_s) ||
        found != 1) {
        return false;
    }
    maths::Vec4 point = side_b;
    point *= param_s;
    point += origin;
    point += side_a;
    core::at(points, 1) = point;
    core::at(kinds, 1) = 0;
    return true;
}

} // namespace render
