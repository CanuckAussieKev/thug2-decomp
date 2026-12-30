// NOT ORIGINAL - (round L) lamps by physics: see lamp_fixtures.h.
#include "engine/gfx/draft/lamp_fixtures.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/rt_display.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>

#include "base/core/checked_index.h"

namespace render::rt {

namespace {

// (the figures and their sources: lamp_fixtures.h)
constexpr std::array<FixtureValues, kLampFixtures> kFixtures{{
    {.name = "unknown", .luminance = 0.0F, .least = 0.0F, .most = 0.0F, .kelvin = 0.0F, .least_area = 0.0F, .most_area = 0.0F},
    {.name = "sodium street light", .luminance = 2.1e4F, .least = 1.0e3F, .most = 1.2e6F, .kelvin = 2000.0F,
     .least_area = 0.01F, .most_area = 0.5F, .lumens = 9500.0F, .least_lumens = 2250.0F, .most_lumens = 55800.0F},
    {.name = "white street light", .luminance = 2.2e4F, .least = 1.5e3F, .most = 1.0e6F, .kelvin = 4000.0F,
     .least_area = 0.01F, .most_area = 0.5F, .lumens = 10000.0F, .least_lumens = 3400.0F, .most_lumens = 50000.0F},
    {.name = "fluorescent tube", .luminance = 1.0e4F, .least = 4.0e3F, .most = 2.8e4F, .kelvin = 4000.0F,
     .least_area = 0.005F, .most_area = 0.6F, .lumens = 3100.0F, .least_lumens = 1190.0F, .most_lumens = 9500.0F,
     .least_width = 0.015F, .most_width = 0.6F, .most_length = 2.44F},
    {.name = "ceiling panel", .luminance = 3.2e3F, .least = 1.0e3F, .most = 2.0e4F, .kelvin = 4000.0F,
     .least_area = 0.05F, .most_area = 1.5F, .lumens = 3600.0F, .least_lumens = 1000.0F, .most_lumens = 10000.0F},
    {.name = "bulb", .luminance = 2.4e4F, .least = 5.0e3F, .most = 2.0e5F, .kelvin = 2800.0F, .least_area = 0.002F,
     .most_area = 0.3F, .lumens = 855.0F, .least_lumens = 120.0F, .most_lumens = 5000.0F},
    {.name = "neon tube", .luminance = 8.7e2F, .least = 45.0F, .most = 1.8e4F, .kelvin = 0.0F, .least_area = 0.001F,
     .most_area = 2.0F, .lumens = 400.0F, .least_lumens = 7.0F, .most_lumens = 21500.0F, .least_width = 0.006F,
     .most_width = 0.15F, .most_length = 10.0F},
    {.name = "sign or lit window", .luminance = 4.0e2F, .least = 5.0e1F, .most = 1.0e3F, .kelvin = 0.0F,
     .least_area = 0.02F, .most_area = 20.0F, .lumens = 1300.0F, .least_lumens = 3.0F, .most_lumens = 63000.0F},
    {.name = "high-bay", .luminance = 2.8e4F, .least = 1.5e3F, .most = 1.0e6F, .kelvin = 4000.0F, .least_area = 0.05F,
     .most_area = 0.5F, .lumens = 25000.0F, .least_lumens = 12000.0F, .most_lumens = 60000.0F},
}};

constexpr std::array<float, 3> kLuma{0.2126F, 0.7152F, 0.0722F};

float luma_of(const std::array<float, 3>& colour)
{
    return (kLuma[0] * colour[0]) + (kLuma[1] * colour[1]) + (kLuma[2] * colour[2]);
}

} // namespace

const FixtureValues& fixture_values(LampFixture fixture)
{
    const auto at = static_cast<std::size_t>(fixture);
    return at < kFixtures.size() ? core::at(kFixtures, at) : kFixtures.front();
}

std::string_view fixture_name(LampFixture fixture) { return fixture_values(fixture).name; }

float colour_kelvin(const std::array<float, 3>& colour)
{
    // linear sRGB -> XYZ -> xy, McCamy's cubic (meaningful from about 2000 to 12 500 K)
    const double r = colour[0];
    const double g = colour[1];
    const double b = colour[2];
    const double big_x = (0.4124 * r) + (0.3576 * g) + (0.1805 * b);
    const double big_y = (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
    const double big_z = (0.0193 * r) + (0.1192 * g) + (0.9505 * b);
    const double sum = big_x + big_y + big_z;
    if (!(sum > 1e-12)) {
        return 0.0F;
    }
    const double x = big_x / sum;
    const double y = big_y / sum;
    const double slope = (x - 0.3320) / (0.1858 - y);
    const double cct = (449.0 * slope * slope * slope) + (3525.0 * slope * slope) + (6823.3 * slope) + 5520.33;
    constexpr double kLeast = 1000.0;
    constexpr double kMost = 25000.0;
    return cct >= kLeast && cct <= kMost ? static_cast<float>(cct) : 0.0F;
}

namespace {
// CIE 1960 uv of a linear sRGB colour (false: black)
bool uv_of(const std::array<float, 3>& colour, double* u, double* v)
{
    const double r = colour[0];
    const double g = colour[1];
    const double b = colour[2];
    const double big_x = (0.4124 * r) + (0.3576 * g) + (0.1805 * b);
    const double big_y = (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
    const double big_z = (0.0193 * r) + (0.1192 * g) + (0.9505 * b);
    const double d = big_x + (15.0 * big_y) + (3.0 * big_z);
    if (!(d > 1e-12)) {
        return false;
    }
    *u = 4.0 * big_x / d;
    *v = 6.0 * big_y / d;
    return true;
}
} // namespace

bool saturated_colour(const std::array<float, 3>& colour)
{
    double u = 0.0;
    double v = 0.0;
    if (!uv_of(colour, &u, &v)) {
        return false; // (black: no colour to tell)
    }
    const float kelvin = colour_kelvin(colour);
    if (!(kelvin > 0.0F)) {
        return true;
    }
    double lu = 0.0;
    double lv = 0.0;
    if (!uv_of(blackbody_colour(kelvin), &lu, &lv)) {
        return true;
    }
    return std::hypot(u - lu, v - lv) > static_cast<double>(kLightDuv);
}

LampFixture fixture_of(const FixtureEvidence& evidence)
{
    constexpr uint8_t kPanelShape = 1;
    constexpr uint8_t kLineShape = 2;
    const bool panel = evidence.shape == kPanelShape;
    const bool line = evidence.shape == kLineShape;
    if (saturated_colour(evidence.colour)) {
        return panel ? LampFixture::kSign : LampFixture::kNeon;
    }
    if (panel && std::abs(evidence.axis[1]) < kVerticalPanel && !evidence.pool) {
        return LampFixture::kSign;
    }
    if (evidence.indoors && evidence.mount >= kHighBayMount) {
        return LampFixture::kHighBay; // (a hall's fitting, whatever its drawn shape: its height decides its kind)
    }
    if (line) {
        return LampFixture::kTube;
    }
    if (evidence.indoors) {
        return panel ? LampFixture::kPanel : LampFixture::kBulb;
    }
    const float kelvin = colour_kelvin(evidence.colour);
    if (kelvin > 0.0F && kelvin < kSodiumKelvin) {
        return LampFixture::kSodiumStreet;
    }
    if (kelvin > 0.0F && kelvin < kFilamentKelvin) {
        return LampFixture::kBulb;
    }
    return LampFixture::kWhiteStreet;
}

bool hot_material(const std::array<float, 3>& vertex_colour, float texture_chroma, bool light_node)
{
    const float r = vertex_colour[0];
    const float g = vertex_colour[1];
    const float b = vertex_colour[2];
    if (light_node || !(r >= kHotLeastBright) || r < g || r < b || !(texture_chroma < kHotTextureChroma)) {
        return false;
    }
    return g >= kHotGreenLeast * r && g <= kHotGreenMost * r && b < kHotMostBlue * r;
}

namespace {
// (Wyman, Sloan and Shirley 2013, "Simple Analytic Approximations to the CIE XYZ Color Matching Functions": a piecewise
// Gaussian of different widths either side of its peak)
double lobe(double nm, double peak, double below, double above)
{
    const double t = (nm - peak) / (nm < peak ? below : above);
    return std::exp(-0.5 * t * t);
}
double photopic(double nm) { return (0.821 * lobe(nm, 568.8, 46.9, 40.5)) + (0.286 * lobe(nm, 530.9, 16.3, 31.1)); }
} // namespace

double blackbody_luminance(float kelvin)
{
    constexpr double kPlanck = 6.62607015e-34;
    constexpr double kLight = 2.99792458e8;
    constexpr double kBoltzmann = 1.380649e-23;
    constexpr double kLumensPerWatt = 683.0;
    constexpr int kFirstNm = 360;
    constexpr int kLastNm = 830;
    const auto t = static_cast<double>(kelvin);
    if (!(t > 0.0)) {
        return 0.0;
    }
    double sum = 0.0;
    for (int nm = kFirstNm; nm <= kLastNm; ++nm) {
        const double metres = nm * 1e-9;
        const double radiance = 2.0 * kPlanck * kLight * kLight /
                                (std::pow(metres, 5.0) * std::expm1(kPlanck * kLight / (metres * kBoltzmann * t)));
        sum += radiance * 1e-9 * photopic(nm); // (W / sr / m^2 per nanometre, 1 nm steps)
    }
    return kLumensPerWatt * sum;
}

HotGlow hot_glow(const std::array<float, 3>& shown, double unit_nits)
{
    const float shown_most = std::max({shown[0], shown[1], shown[2]});
    if (!(shown_most > 0.0F) || !(unit_nits > 0.0)) {
        return {};
    }
    HotGlow best;
    double best_distance = 0.0;
    for (float kelvin = kHotLeastKelvin; kelvin <= kHotMostKelvin; kelvin += kHotKelvinStep) {
        const double nits = blackbody_luminance(kelvin) * static_cast<double>(kHotEmissivity);
        const std::array<float, 3> hue = blackbody_colour(kelvin); // (luma 1)
        std::array<double, 3> drawn{};
        for (std::size_t k = 0; k < 3; ++k) {
            const double linear = std::min(static_cast<double>(core::at(hue, k)) * nits / unit_nits, 1.0);
            core::at(drawn, k) = display_from_linear(linear);
        }
        const double drawn_most = std::max({drawn[0], drawn[1], drawn[2]});
        if (!(drawn_most > 0.0)) {
            continue;
        }
        double distance = 0.0;
        for (std::size_t k = 0; k < 3; ++k) {
            const double d = (core::at(drawn, k) / drawn_most) - static_cast<double>(core::at(shown, k) / shown_most);
            distance += d * d;
        }
        if (best.kelvin == 0.0F || distance < best_distance) {
            best = {.kelvin = kelvin, .nits = static_cast<float>(nits)};
            best_distance = distance;
        }
    }
    return best;
}

bool high_bay_fitting(LampFixture kind, bool roofed, float copies_mount)
{
    if (kind == LampFixture::kSign || kind == LampFixture::kNeon || kind == LampFixture::kHighBay) {
        return false;
    }
    return roofed && copies_mount >= kHighBayMount;
}

bool painted_band(float brightest_texel, float material_m2, float lamp_m2)
{
    return brightest_texel < kLeastLampTexel && lamp_m2 > 0.0F && material_m2 >= kPanelShare * lamp_m2;
}

namespace {

using Point = std::array<float, 3>;

Point mean_of(const Point& a, const Point& b)
{
    return {(a[0] + b[0]) * 0.5F, (a[1] + b[1]) * 0.5F, (a[2] + b[2]) * 0.5F};
}

float rail_distance(const RailSegment& rail, const Point& p)
{
    const Point d{rail[3] - rail[0], rail[4] - rail[1], rail[5] - rail[2]};
    const Point e{p[0] - rail[0], p[1] - rail[1], p[2] - rail[2]};
    const float length2 = (d[0] * d[0]) + (d[1] * d[1]) + (d[2] * d[2]);
    const float t =
        length2 > 0.0F ? std::clamp(((e[0] * d[0]) + (e[1] * d[1]) + (e[2] * d[2])) / length2, 0.0F, 1.0F) : 0.0F;
    return std::hypot(e[0] - (t * d[0]), e[1] - (t * d[1]), e[2] - (t * d[2]));
}

float triangle_size(const FixtureTriangle& t)
{
    const Point u{t[1][0] - t[0][0], t[1][1] - t[0][1], t[1][2] - t[0][2]};
    const Point v{t[2][0] - t[0][0], t[2][1] - t[0][1], t[2][2] - t[0][2]};
    return 0.5F * std::hypot((u[1] * v[2]) - (u[2] * v[1]), (u[2] * v[0]) - (u[0] * v[2]), (u[0] * v[1]) - (u[1] * v[0]));
}

} // namespace

float share_along_rails(std::span<const FixtureTriangle> triangles, std::span<const RailSegment> rails)
{
    float on = 0.0F;
    float all = 0.0F;
    for (const FixtureTriangle& t : triangles) {
        const std::array<Point, 4> points{Point{(t[0][0] + t[1][0] + t[2][0]) / 3.0F, (t[0][1] + t[1][1] + t[2][1]) / 3.0F,
                                                (t[0][2] + t[1][2] + t[2][2]) / 3.0F},
                                          mean_of(t[0], t[1]), mean_of(t[1], t[2]), mean_of(t[2], t[0])};
        const auto near = std::ranges::count_if(points, [&](const Point& p) {
            return std::ranges::any_of(rails, [&](const RailSegment& r) { return rail_distance(r, p) < kRailThickness; });
        });
        const float size = triangle_size(t);
        all += size;
        on += size * static_cast<float>(near) / static_cast<float>(points.size());
    }
    return all > 0.0F ? on / all : 0.0F;
}

} // namespace render::rt
