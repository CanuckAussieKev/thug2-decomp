// NOT ORIGINAL - the camera's auto white balance: see rt_white_balance.h.
#include "engine/gfx/rt_white_balance.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace render::rt {

namespace {

using Matrix = std::array<std::array<double, 3>, 3>;

// linear Rec. 709 (D65) <-> CIE XYZ (IEC 61966-2-1's)
constexpr Matrix kXyzFromRgb{{{0.4124, 0.3576, 0.1805}, {0.2126, 0.7152, 0.0722}, {0.0193, 0.1192, 0.9505}}};
constexpr Matrix kRgbFromXyz{{{3.2406, -1.5372, -0.4986}, {-0.9689, 1.8758, 0.0415}, {0.0557, -0.2040, 1.0570}}};
// CAT16's cone space (CIE 2022, Li et al. 2017)
constexpr Matrix kCat16{{{0.401288, 0.650173, -0.051461}, {-0.250268, 1.204414, 0.045854}, {-0.002079, 0.048952, 0.953127}}};
constexpr std::array<double, 3> kD65{0.95047, 1.0, 1.08883};
constexpr double kMired = 1.0e6;

Matrix times(const Matrix& a, const Matrix& b)
{
    Matrix out{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 3; ++k) {
                sum += a.at(r).at(k) * b.at(k).at(c);
            }
            out.at(r).at(c) = sum;
        }
    }
    return out;
}

std::array<double, 3> transformed(const Matrix& m, const std::array<double, 3>& v)
{
    std::array<double, 3> out{};
    for (std::size_t r = 0; r < 3; ++r) {
        out.at(r) = (m.at(r).at(0) * v.at(0)) + (m.at(r).at(1) * v.at(1)) + (m.at(r).at(2) * v.at(2));
    }
    return out;
}

Matrix inverse(const Matrix& m)
{
    const double a = m.at(0).at(0);
    const double b = m.at(0).at(1);
    const double c = m.at(0).at(2);
    const double d = m.at(1).at(0);
    const double e = m.at(1).at(1);
    const double f = m.at(1).at(2);
    const double g = m.at(2).at(0);
    const double h = m.at(2).at(1);
    const double i = m.at(2).at(2);
    const double det = (a * ((e * i) - (f * h))) - (b * ((d * i) - (f * g))) + (c * ((d * h) - (e * g)));
    const double s = 1.0 / det;
    return {{{((e * i) - (f * h)) * s, ((c * h) - (b * i)) * s, ((b * f) - (c * e)) * s},
             {((f * g) - (d * i)) * s, ((a * i) - (c * g)) * s, ((c * d) - (a * f)) * s},
             {((d * h) - (e * g)) * s, ((b * g) - (a * h)) * s, ((a * e) - (b * d)) * s}}};
}

// The Planckian locus's xy at `kelvin` (Kim et al. 2002's cubic splines, 1 667 - 25 000 K) as XYZ with Y 1.
std::array<double, 3> locus_xyz(double kelvin)
{
    const double t = std::clamp(kelvin, 1667.0, 25000.0);
    const double t1 = 1.0 / t;
    const double t2 = t1 * t1;
    const double t3 = t2 * t1;
    const double x = t <= 4000.0 ? (-0.2661239e9 * t3) - (0.2343589e6 * t2) + (0.8776956e3 * t1) + 0.179910
                                 : (-3.0258469e9 * t3) + (2.1070379e6 * t2) + (0.2226347e3 * t1) + 0.240390;
    const double x2 = x * x;
    const double x3 = x2 * x;
    double y = 0.0;
    if (t <= 2222.0) {
        y = (-1.1063814 * x3) - (1.34811020 * x2) + (2.18555832 * x) - 0.20219683;
    } else if (t <= 4000.0) {
        y = (-0.9549476 * x3) - (1.37418593 * x2) + (2.09137015 * x) - 0.16748867;
    } else {
        y = (3.0817580 * x3) - (5.87338670 * x2) + (3.75112997 * x) - 0.37001483;
    }
    return {x / y, 1.0, (1.0 - x - y) / y};
}

} // namespace

float awb_kelvin(const AwbRgb& light)
{
    const std::array<double, 3> rgb{std::max(0.0F, light.at(0)), std::max(0.0F, light.at(1)),
                                    std::max(0.0F, light.at(2))};
    const std::array<double, 3> xyz = transformed(kXyzFromRgb, rgb);
    const double sum = xyz.at(0) + xyz.at(1) + xyz.at(2);
    if (!(sum > 1e-20)) {
        return 0.0F;
    }
    const double x = xyz.at(0) / sum;
    const double y = xyz.at(1) / sum;
    const double slope = (x - 0.3320) / (0.1858 - y);
    const double cct = (449.0 * slope * slope * slope) + (3525.0 * slope * slope) + (6823.3 * slope) + 5520.33;
    if (!(cct >= 1000.0 && cct <= 25000.0)) {
        return 0.0F;
    }
    return static_cast<float>(cct);
}

float awb_target_kelvin(const AwbRgb& illuminant)
{
    const float cct = awb_kelvin(illuminant);
    return cct > 0.0F ? std::clamp(cct, kAwbLeastKelvin, kAwbMostKelvin) : 0.0F;
}

bool awb_votes(const AwbRgb& light) { return awb_kelvin(light) >= kAwbLeastKelvin; }

float awb_estimate_kelvin(const AwbRgb& voted, const AwbRgb& all)
{
    const float from_voted = awb_target_kelvin(voted);
    return from_voted > 0.0F ? from_voted : awb_target_kelvin(all);
}

float awb_adapt(float now, float target, float seconds)
{
    if (!(now > 0.0F) || !(seconds > 0.0F)) {
        return target;
    }
    const double was = kMired / static_cast<double>(now);
    const double wanted = kMired / static_cast<double>(target);
    const double moved = was + ((wanted - was) * (1.0 - std::exp(-static_cast<double>(seconds) / kAwbSeconds)));
    return static_cast<float>(kMired / moved);
}

AwbMatrix awb_matrix(float kelvin)
{
    const std::array<double, 3> source = transformed(kCat16, locus_xyz(kelvin));
    const std::array<double, 3> display = transformed(kCat16, kD65);
    Matrix scale{};
    for (std::size_t k = 0; k < 3; ++k) {
        scale.at(k).at(k) = display.at(k) / source.at(k);
    }
    const Matrix adapt = times(inverse(kCat16), times(scale, kCat16));
    const Matrix rgb = times(kRgbFromXyz, times(adapt, kXyzFromRgb));
    AwbMatrix out{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.at(r).at(c) = static_cast<float>(rgb.at(r).at(c));
        }
    }
    return out;
}

AwbRgb awb_apply(const AwbMatrix& matrix, const AwbRgb& colour)
{
    AwbRgb out{};
    for (std::size_t r = 0; r < 3; ++r) {
        out.at(r) = (matrix.at(r).at(0) * colour.at(0)) + (matrix.at(r).at(1) * colour.at(1)) +
                    (matrix.at(r).at(2) * colour.at(2));
    }
    return out;
}

const char* const kWhiteBalanceGlsl = R"(
// (round U0b LIGHT COLOUR - engine/gfx/rt_white_balance.h: the twins of awb_kelvin, awb_target_kelvin, awb_votes,
// awb_estimate_kelvin, awb_adapt, awb_matrix)
float awb_kelvin(vec3 light)
{
    vec3 rgb = max(light, vec3(0.0));
    vec3 xyz = vec3(dot(vec3(0.4124, 0.3576, 0.1805), rgb), dot(vec3(0.2126, 0.7152, 0.0722), rgb),
                    dot(vec3(0.0193, 0.1192, 0.9505), rgb));
    float sum = xyz.x + xyz.y + xyz.z;
    if (!(sum > 1.0e-20)) {
        return 0.0;
    }
    float x = xyz.x / sum;
    float y = xyz.y / sum;
    float n = (x - 0.3320) / (0.1858 - y);
    float cct = 449.0 * n * n * n + 3525.0 * n * n + 6823.3 * n + 5520.33;
    if (!(cct >= 1000.0 && cct <= 25000.0)) {
        return 0.0;
    }
    return cct;
}
float awb_target_kelvin(vec3 illuminant)
{
    float cct = awb_kelvin(illuminant);
    return cct > 0.0 ? clamp(cct, AWB_LEAST_KELVIN, AWB_MOST_KELVIN) : 0.0;
}
bool awb_votes(vec3 light)
{
    return awb_kelvin(light) >= AWB_LEAST_KELVIN;
}
float awb_estimate_kelvin(vec3 voted, vec3 all)
{
    float from_voted = awb_target_kelvin(voted);
    return from_voted > 0.0 ? from_voted : awb_target_kelvin(all);
}
float awb_adapt(float now, float target, float seconds)
{
    if (!(now > 0.0) || !(seconds > 0.0)) {
        return target;
    }
    float was = 1.0e6 / now;
    float wanted = 1.0e6 / target;
    return 1.0e6 / (was + (wanted - was) * (1.0 - exp(-seconds / AWB_SECONDS)));
}
vec3 awb_locus_xyz(float kelvin)
{
    float t = clamp(kelvin, 1667.0, 25000.0);
    float t1 = 1.0 / t;
    float t2 = t1 * t1;
    float t3 = t2 * t1;
    float x = t <= 4000.0 ? -0.2661239e9 * t3 - 0.2343589e6 * t2 + 0.8776956e3 * t1 + 0.179910
                          : -3.0258469e9 * t3 + 2.1070379e6 * t2 + 0.2226347e3 * t1 + 0.240390;
    float x2 = x * x;
    float x3 = x2 * x;
    float y = t <= 2222.0 ? -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683
            : t <= 4000.0 ? -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867
                          : 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;
    return vec3(x / y, 1.0, (1.0 - x - y) / y);
}
// (GLSL's mat3 is column-major: transpose() of each row-major table)
mat3 awb_rgb_matrix(float kelvin)
{
    mat3 xyz_from_rgb = transpose(mat3(0.4124, 0.3576, 0.1805, 0.2126, 0.7152, 0.0722, 0.0193, 0.1192, 0.9505));
    mat3 rgb_from_xyz = transpose(mat3(3.2406, -1.5372, -0.4986, -0.9689, 1.8758, 0.0415, 0.0557, -0.2040, 1.0570));
    mat3 cat16 = transpose(mat3(0.401288, 0.650173, -0.051461, -0.250268, 1.204414, 0.045854, -0.002079, 0.048952,
                                0.953127));
    vec3 source = cat16 * awb_locus_xyz(kelvin);
    vec3 display = cat16 * vec3(0.95047, 1.0, 1.08883);
    mat3 scale = mat3(vec3(display.x / source.x, 0.0, 0.0), vec3(0.0, display.y / source.y, 0.0),
                      vec3(0.0, 0.0, display.z / source.z));
    return rgb_from_xyz * inverse(cat16) * scale * cat16 * xyz_from_rgb;
}
)";

} // namespace render::rt
