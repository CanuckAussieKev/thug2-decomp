// NOT ORIGINAL - thug2_brdf_check.exe: round M's light model (engine/gfx/rt_brdf.h) and material table
// (engine/gfx/rt_material_table.h) checked on the processor - no game, no device:
//   - Fresnel: F0 face-on, 1 at grazing;
//   - the white furnace: a surface in an environment of radiance 1 returns at most 1 at every roughness and view angle
//     (the specular lobe of a white metal with its multiple-scattering compensation, a white dielectric's specular
//     plus its coupled diffuse, cloth's sheen over its base), integrated numerically (GGX importance sampling for the
//     lobe, a fine sphere grid for the broad ones);
//   - direct() is the sum of its parts at a few directions; skin's wrap keeps Lambert's total over a sphere of lights;
//   - the material table: kinds looked up from the surface maps' classes and the detail kinds, values recomputed from
//     their cited sources (an index's F0, Jensen et al.'s skin coefficients).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_material_table.h"
#include "tests/no_error_dialogs.h"

namespace {

namespace brdf = render::rt::brdf;
using render::rt::MaterialKind;

int g_failures = 0;
int g_passes = 0;

void expect(bool ok, const std::string& what)
{
    if (ok) {
        ++g_passes;
    } else {
        ++g_failures;
    }
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

std::string number(double value)
{
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.4f", value);
    return text.data();
}

// The Hammersley point i of n (radical inverse in base 2).
std::array<float, 2> hammersley(uint32_t i, uint32_t n)
{
    uint32_t bits = i;
    bits = (bits << 16U) | (bits >> 16U);
    bits = ((bits & 0x55555555U) << 1U) | ((bits & 0xAAAAAAAAU) >> 1U);
    bits = ((bits & 0x33333333U) << 2U) | ((bits & 0xCCCCCCCCU) >> 2U);
    bits = ((bits & 0x0F0F0F0FU) << 4U) | ((bits & 0xF0F0F0F0U) >> 4U);
    bits = ((bits & 0x00FF00FFU) << 8U) | ((bits & 0xFF00FF00U) >> 8U);
    return {(static_cast<float>(i) + 0.5F) / static_cast<float>(n), static_cast<float>(bits) * 2.3283064365386963e-10F};
}

constexpr uint32_t kSamples = 1U << 16U;

// The compensated specular lobe's directional albedo for one channel's F0 (normal +z, the eye at angle acos(nv)),
// integrated by importance-sampling GGX's normals.
double lobe_albedo(float f0, float nv, float roughness)
{
    const float alpha = brdf::alpha_of(roughness);
    const brdf::Vec3 v{std::sqrt(std::max(1.0F - (nv * nv), 0.0F)), 0.0F, nv};
    const brdf::Dfg terms = brdf::dfg(nv, roughness);
    double sum = 0.0;
    for (uint32_t i = 0; i < kSamples; ++i) {
        const std::array<float, 2> u = hammersley(i, kSamples);
        const float phi = 2.0F * brdf::kPi * std::get<0>(u);
        const float cos_h = std::sqrt((1.0F - std::get<1>(u)) / (1.0F + (((alpha * alpha) - 1.0F) * std::get<1>(u))));
        const float sin_h = std::sqrt(std::max(1.0F - (cos_h * cos_h), 0.0F));
        const brdf::Vec3 h{sin_h * std::cos(phi), sin_h * std::sin(phi), cos_h};
        const float vh = brdf::dot(v, h);
        const brdf::Vec3 l{(2.0F * vh * h.x) - v.x, (2.0F * vh * h.y) - v.y, (2.0F * vh * h.z) - v.z};
        if (l.z <= 0.0F || vh <= 0.0F) {
            continue;
        }
        const float vis = brdf::smith_visibility(std::max(nv, brdf::kLeastCosine), l.z, alpha);
        sum += static_cast<double>(4.0F * vis * brdf::fresnel(f0, vh) * l.z * vh / cos_h);
    }
    return (sum / kSamples) * static_cast<double>(brdf::compensation(f0, terms));
}

// A broad lobe's directional albedo by a sphere grid: the radiance direct() returns per unit `light`, over the
// hemisphere of lights of radiance 1 (each cell's light = its solid angle / pi).
double grid_albedo(const brdf::Material& m, float nv, std::size_t channel)
{
    constexpr int kSteps = 512;
    const brdf::Vec3 n{0.0F, 0.0F, 1.0F};
    const brdf::Vec3 v{std::sqrt(std::max(1.0F - (nv * nv), 0.0F)), 0.0F, nv};
    double sum = 0.0;
    for (int a = 0; a < kSteps; ++a) {
        const float cos_t = (static_cast<float>(a) + 0.5F) / kSteps; // uniform in cos theta: equal solid angles
        const float sin_t = std::sqrt(1.0F - (cos_t * cos_t));
        for (int b = 0; b < kSteps; ++b) {
            const float phi = 2.0F * brdf::kPi * (static_cast<float>(b) + 0.5F) / kSteps;
            const brdf::Vec3 l{sin_t * std::cos(phi), sin_t * std::sin(phi), cos_t};
            const float cell = 2.0F * brdf::kPi / (kSteps * kSteps);
            const float light = cell / brdf::kPi;
            const brdf::Rgb out = brdf::direct(m, n, v, l, {light, light, light});
            sum += static_cast<double>(core::at(out, channel));
        }
    }
    return sum;
}

// The split-sum terms of the uncompensated lobe (F0 x a + b its directional albedo), integrated: the DFG table's source.
brdf::Dfg integrate_dfg(float nv, float roughness, uint32_t samples)
{
    const float alpha = brdf::alpha_of(roughness);
    const float cosine = std::max(nv, brdf::kLeastCosine);
    const brdf::Vec3 v{std::sqrt(std::max(1.0F - (cosine * cosine), 0.0F)), 0.0F, cosine};
    double a = 0.0;
    double b = 0.0;
    for (uint32_t i = 0; i < samples; ++i) {
        const std::array<float, 2> u = hammersley(i, samples);
        const float phi = 2.0F * brdf::kPi * std::get<0>(u);
        const float cos_h = std::sqrt((1.0F - std::get<1>(u)) / (1.0F + (((alpha * alpha) - 1.0F) * std::get<1>(u))));
        const float sin_h = std::sqrt(std::max(1.0F - (cos_h * cos_h), 0.0F));
        const brdf::Vec3 h{sin_h * std::cos(phi), sin_h * std::sin(phi), cos_h};
        const float vh = brdf::dot(v, h);
        const brdf::Vec3 l{(2.0F * vh * h.x) - v.x, (2.0F * vh * h.y) - v.y, (2.0F * vh * h.z) - v.z};
        if (l.z <= 0.0F || vh <= 0.0F) {
            continue;
        }
        const double g = static_cast<double>(4.0F * brdf::smith_visibility(cosine, l.z, alpha) * l.z * vh / cos_h);
        const double fc = std::pow(1.0 - static_cast<double>(vh), 5.0);
        a += g * (1.0 - fc);
        b += g * fc;
    }
    return {.a = static_cast<float>(a / samples), .b = static_cast<float>(b / samples)};
}

// `--table`: rt_brdf.h's kDfgTable printed (rows by roughness, columns by sqrt(N.V), each a then b).
void print_table()
{
    constexpr uint32_t kTableSamples = 1U << 20U;
    std::printf("inline constexpr std::array<float, kDfgSize * kDfgSize * 2> kDfgTable{{\n");
    for (std::size_t row = 0; row < brdf::kDfgSize; ++row) {
        std::printf("   ");
        for (std::size_t column = 0; column < brdf::kDfgSize; ++column) {
            const float roughness = static_cast<float>(row) / static_cast<float>(brdf::kDfgSize - 1);
            const float root = static_cast<float>(column) / static_cast<float>(brdf::kDfgSize - 1);
            const brdf::Dfg terms = integrate_dfg(root * root, roughness, kTableSamples);
            std::printf(" %.5fF, %.5fF,", static_cast<double>(terms.a), static_cast<double>(terms.b));
        }
        std::printf("\n");
    }
    std::printf("}};\n");
}

// The table read back against a fresh integration between its points.
void check_table_dfg()
{
    double worst = 0.0;
    for (const float r : {0.06F, 0.13F, 0.27F, 0.41F, 0.58F, 0.79F, 0.93F}) {
        for (const float nv : {0.03F, 0.11F, 0.23F, 0.47F, 0.66F, 0.89F}) {
            const brdf::Dfg read = brdf::dfg(nv, r);
            const brdf::Dfg truth = integrate_dfg(nv, r, kSamples);
            worst = std::max({worst, std::fabs(static_cast<double>(read.a - truth.a)), std::fabs(static_cast<double>(read.b - truth.b))});
        }
    }
    expect(worst < 0.02, "the DFG table between its points within 0.02 of the integral (16 x 16: the white furnace above is the measure) - " + number(worst));
}

void check_fresnel()
{
    expect(std::fabs(brdf::fresnel(0.04F, 1.0F) - 0.04F) < 1.0e-6F, "Fresnel face-on is F0 (0.04)");
    expect(std::fabs(brdf::fresnel(0.04F, 0.0F) - 1.0F) < 1.0e-6F, "Fresnel at grazing is 1 (dielectric)");
    expect(std::fabs(brdf::fresnel(0.56F, 0.0F) - 1.0F) < 1.0e-6F, "Fresnel at grazing is 1 (iron)");
    const brdf::Rgb e = brdf::specular_albedo({0.04F, 0.04F, 0.04F}, 0.02F, 0.045F);
    expect(std::get<0>(e) > 0.6F, "a smooth dielectric seen at grazing reflects most of its environment (" +
                                      number(std::get<0>(e)) + ")");
}

void check_furnace()
{
    const std::array<float, 8> roughness{0.045F, 0.1F, 0.2F, 0.35F, 0.5F, 0.7F, 0.85F, 1.0F};
    const std::array<float, 6> views{0.05F, 0.15F, 0.3F, 0.5F, 0.75F, 1.0F};
    double worst_metal_high = 0.0;
    double worst_metal_low = 1.0;
    double worst_dielectric = 0.0;
    double worst_dielectric_low = 1.0;
    double uncompensated_low = 1.0;
    for (const float r : roughness) {
        for (const float nv : views) {
            // a white metal (F0 1): the compensated lobe alone
            const double metal = lobe_albedo(1.0F, nv, r);
            worst_metal_high = std::max(worst_metal_high, metal);
            worst_metal_low = std::min(worst_metal_low, metal);
            uncompensated_low = std::min(uncompensated_low, metal / static_cast<double>(brdf::compensation(1.0F, brdf::dfg(nv, r))));
            // a white dielectric (albedo 1, F0 0.04): its lobe plus the coupled Lambert, which integrates to 1 - E
            const double lobe = lobe_albedo(0.04F, nv, r);
            const double diffuse = 1.0 - static_cast<double>(std::get<0>(brdf::specular_albedo({0.04F, 0.04F, 0.04F}, nv, r)));
            worst_dielectric = std::max(worst_dielectric, lobe + diffuse);
            worst_dielectric_low = std::min(worst_dielectric_low, lobe + diffuse);
        }
    }
    std::printf("     white metal, compensated: %.4f - %.4f (uncompensated down to %.4f); white dielectric: %.4f - %.4f\n",
                worst_metal_low, worst_metal_high, uncompensated_low, worst_dielectric_low, worst_dielectric);
    expect(worst_metal_high <= 1.03, "white furnace, metal: no lobe over 1 (+3% for the DFG fit) - " + number(worst_metal_high));
    expect(worst_metal_low >= 0.95, "white furnace, metal: the compensation keeps the rough lobe's energy - " +
                                        number(worst_metal_low) + " (without it " + number(uncompensated_low) + ")");
    expect(worst_dielectric <= 1.02, "white furnace, dielectric + diffuse at most 1 (+2%) - " + number(worst_dielectric));
    expect(worst_dielectric_low >= 0.97, "white furnace, dielectric + diffuse within 3% of 1 - " + number(worst_dielectric_low));
}

void check_direct_parts()
{
    brdf::Material m;
    m.albedo = {0.5F, 0.4F, 0.3F};
    m.f0 = {0.04F, 0.04F, 0.04F};
    m.roughness = 0.4F;
    const brdf::Vec3 n{0.0F, 0.0F, 1.0F};
    const brdf::Vec3 v = brdf::normalise({0.3F, 0.1F, 0.9F});
    const brdf::Vec3 l = brdf::normalise({-0.4F, 0.2F, 0.8F});
    const brdf::Rgb out = brdf::direct(m, n, v, l, {2.0F, 2.0F, 2.0F});
    const float nl = brdf::dot(n, l);
    const float nv = brdf::dot(n, v);
    const brdf::Vec3 h = brdf::normalise({v.x + l.x, v.y + l.y, v.z + l.z});
    const float alpha = brdf::alpha_of(m.roughness);
    const float spec = brdf::kPi * brdf::ggx_distribution(brdf::dot(n, h), alpha) * brdf::smith_visibility(nv, nl, alpha) *
                       brdf::fresnel(0.04F, brdf::dot(v, h)) * brdf::compensation(0.04F, brdf::dfg(nv, m.roughness)) * nl;
    const float e = std::get<0>(brdf::specular_albedo(m.f0, nv, m.roughness));
    const float red = 2.0F * ((0.5F * (1.0F - e) * nl) + spec);
    expect(std::fabs(std::get<0>(out) - red) < 1.0e-5F, "direct() = light x (albedo (1 - E) N.L + pi D V F comp N.L)");
    expect(std::get<0>(brdf::direct(m, n, v, {0.0F, 0.6F, -0.8F}, {1.0F, 1.0F, 1.0F})) == 0.0F, "no light from below the surface");
    // skin: the wrap keeps Lambert's total over a sphere of light directions
    constexpr int kSteps = 1024;
    double lambert = 0.0;
    double wrapped = 0.0;
    brdf::Material skin;
    skin.albedo = {1.0F, 1.0F, 1.0F};
    skin.f0 = {0.0F, 0.0F, 0.0F};
    skin.roughness = 1.0F;
    skin.scatter_mm = render::rt::kSkinScatterMm;
    skin.curvature_mm = 5.0F; // (red's w 0.73)
    brdf::Material plain = skin;
    plain.scatter_mm = {};
    for (int a = 0; a < kSteps; ++a) {
        const float z = -1.0F + (2.0F * (static_cast<float>(a) + 0.5F) / kSteps);
        const float r = std::sqrt(1.0F - (z * z));
        const brdf::Vec3 dir{r, 0.0F, z};
        lambert += static_cast<double>(std::get<0>(brdf::direct(plain, n, n, dir, {1.0F, 1.0F, 1.0F})));
        wrapped += static_cast<double>(std::get<0>(brdf::direct(skin, n, n, dir, {1.0F, 1.0F, 1.0F})));
    }
    expect(std::fabs((wrapped / lambert) - 1.0) < 0.01, "skin's wrap keeps Lambert's light over a sphere of lights - " +
                                                            number(wrapped / lambert));
}

void check_sheen()
{
    brdf::Material cloth;
    cloth.albedo = {1.0F, 1.0F, 1.0F};
    cloth.f0 = {0.04F, 0.04F, 0.04F};
    cloth.roughness = 0.88F;
    cloth.sheen = {0.5F, 0.5F, 0.5F}; // (far above a fibre's 0.04: the bound under test)
    cloth.sheen_roughness = 0.6F;
    double worst = 0.0;
    for (const float nv : {0.1F, 0.4F, 0.8F, 1.0F}) {
        worst = std::max(worst, grid_albedo(cloth, nv, 0));
    }
    expect(worst <= 1.0, "white furnace, cloth's sheen over its base at most 1 - " + number(worst));
}

void check_hair()
{
    // a white fibre (no absorption) lit from every direction of a sphere: what it sends toward the eye at most 1
    constexpr int kSteps = 400;
    const brdf::Vec3 t{0.0F, 1.0F, 0.0F};
    double worst = 0.0;
    for (const brdf::Vec3 v : {brdf::Vec3{0.0F, 0.0F, 1.0F}, brdf::normalise({0.0F, 0.5F, 0.8F}), brdf::normalise({0.6F, -0.3F, 0.7F})}) {
        for (const float roughness : {0.3F, 0.42F, 0.6F}) {
            double sum = 0.0;
            for (int a = 0; a < kSteps; ++a) {
                const float z = -1.0F + (2.0F * (static_cast<float>(a) + 0.5F) / kSteps);
                const float r = std::sqrt(1.0F - (z * z));
                for (int b = 0; b < kSteps; ++b) {
                    const float phi = 2.0F * brdf::kPi * (static_cast<float>(b) + 0.5F) / kSteps;
                    const brdf::Vec3 l{r * std::cos(phi), r * std::sin(phi), z};
                    const float light = (4.0F * brdf::kPi / (kSteps * kSteps)) / brdf::kPi;
                    sum += static_cast<double>(std::get<0>(brdf::hair_direct({1.0F, 1.0F, 1.0F}, roughness, t, v, l, {light, light, light})));
                }
            }
            worst = std::max(worst, sum);
        }
    }
    expect(worst <= 1.005, "a white hair fibre in a white furnace returns at most 1 (+0.5%: the grid integral) - " + number(worst));
}

void check_table()
{
    using render::rt::kind_of_detail;
    using render::rt::kind_of_map_class;
    using render::rt::material_f0;
    using render::rt::material_values;
    expect(kind_of_map_class(4) == MaterialKind::kMetal && std::fabs(std::get<0>(material_f0(MaterialKind::kMetal)) - 0.56F) < 1e-6F,
           "a metal-classed map is iron, F0 0.56 (Hoffman 2013)");
    expect(std::fabs(std::get<0>(material_f0(MaterialKind::kWater)) - 0.0204F) < 2e-4F, "water's F0 from n 1.333: 0.0204");
    expect(std::fabs(std::get<0>(material_f0(MaterialKind::kGlass)) - 0.0426F) < 2e-4F, "glass's F0 from n 1.52: 0.0426");
    expect(std::fabs(std::get<0>(material_f0(MaterialKind::kHair)) - 0.0465F) < 2e-4F, "keratin's F0 from n 1.55: 0.0465");
    // Jensen et al. 2001 skin1: 1 / sqrt(3 sigma_a (sigma_a + sigma_s')) per channel
    constexpr std::array<float, 3> kScatter{0.74F, 0.88F, 1.01F};
    constexpr std::array<float, 3> kAbsorb{0.032F, 0.17F, 0.48F};
    bool skin = kind_of_map_class(12) == MaterialKind::kSkin;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float a = core::at(kAbsorb, ch);
        const float path = 1.0F / std::sqrt(3.0F * a * (a + core::at(kScatter, ch)));
        skin = skin && std::fabs(path - core::at(material_values(MaterialKind::kSkin).scatter_mm, ch)) < 0.01F;
    }
    expect(skin, "skin's mean free path from Jensen et al.'s skin1 coefficients (3.67, 1.37, 0.68 mm)");
    expect(kind_of_detail(4) == MaterialKind::kBrick && material_values(MaterialKind::kBrick).relief_mm == 6.0F,
           "a brick detail kind is brick: its joint 6 mm deep (BIA TN 7B's 1/4 in rake)");
    expect(kind_of_map_class(200) == MaterialKind::kPainted, "an unknown class is painted");
    bool sources = true;
    for (const render::rt::MaterialValues& values : render::rt::kMaterialTable) {
        sources = sources && !values.source.empty() && !values.name.empty() && values.roughness >= 0.0F && values.roughness <= 1.0F;
    }
    expect(sources, "every kind names its source and has a roughness in 0 - 1");
    expect(material_values(MaterialKind::kGlass).light_transmission > 0.8F && material_values(MaterialKind::kGlass).air_transmission == 0.0F,
           "glass lets light through, not air");
}

// (round POP) The shading normal: a vertex normal near its face kept, one lying in the surface dropped for the face's,
// the side kept, continuous where kept.
void check_shading_normal()
{
    const brdf::Vec3 face{-1.0F, 0.0F, 0.0F};
    auto alike = [](const brdf::Vec3& a, const brdf::Vec3& b) {
        return std::fabs(a.x - b.x) < 1.0e-5F && std::fabs(a.y - b.y) < 1.0e-5F && std::fabs(a.z - b.z) < 1.0e-5F;
    };
    const brdf::Vec3 smooth = brdf::normalise({-1.0F, 0.5F, 0.0F}); // (27 degrees off: a smoothing)
    expect(alike(brdf::shading_normal(smooth, face), smooth), "a vertex normal 27 degrees from its face is used as it is");
    const brdf::Vec3 back{-smooth.x, -smooth.y, -smooth.z};
    expect(alike(brdf::shading_normal(back, face), back), "... on its own side of the face (a drawn back face's)");
    expect(alike(brdf::shading_normal({0.0F, 1.0F, 0.0F}, face), face) && alike(brdf::shading_normal({0.0F, -0.851F, -0.525F}, face), face),
           "a vertex normal lying in the surface (Training's grate) gives the face's own");
    float worst = 0.0F;
    brdf::Vec3 last = brdf::shading_normal({0.0F, 1.0F, 0.0F}, face);
    for (int k = 1; k <= 900; ++k) {
        const float a = static_cast<float>(k) * 0.1F * brdf::kPi / 180.0F; // (0 - 90 degrees from the plane)
        const brdf::Vec3 n = brdf::shading_normal({-std::sin(a), std::cos(a), 0.0F}, face);
        worst = std::max(worst, std::sqrt(((n.x - last.x) * (n.x - last.x)) + ((n.y - last.y) * (n.y - last.y))));
        last = n;
    }
    expect(worst < 0.02F, "the shading normal turns smoothly as the vertex normal leaves the plane (largest step " +
                              std::to_string(worst) + " a 0.1 degree step)");
}

// (round RR4) The smooth surface against its triangles (rt_brdf.h smooth_lift, ray_start), on coarse bodies whose smooth
// shape is known. A light ray toward a direction in front of the shading normal and behind the triangle's plane: from
// the triangle's own point the body's own triangles stop it (what the old cut stood for); from the smooth surface over
// the point they don't; a hollow has no lift and stops them all (nothing leaks through a sheet from its hollow side);
// a ray above the triangle's plane is never touched. And the light a distant lamp leaves on a white diffuser by the old
// rule (nothing behind the triangle's plane) and by the new one against the sphere's own cosine.
struct ProbeMesh {
    std::vector<brdf::Vec3> points;
    std::vector<brdf::Vec3> normals;
    std::vector<std::array<std::size_t, 3>> triangles;
};
brdf::Vec3 added(const brdf::Vec3& a, const brdf::Vec3& b, float s) { return {a.x + (b.x * s), a.y + (b.y * s), a.z + (b.z * s)}; }
brdf::Vec3 crossed(const brdf::Vec3& a, const brdf::Vec3& b)
{
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}
ProbeMesh probe_sphere(std::size_t slices, std::size_t stacks, float radius)
{
    ProbeMesh m;
    for (std::size_t j = 0; j <= stacks; ++j) {
        for (std::size_t i = 0; i < slices; ++i) {
            const float theta = brdf::kPi * static_cast<float>(j) / static_cast<float>(stacks);
            const float phi = 2.0F * brdf::kPi * static_cast<float>(i) / static_cast<float>(slices);
            const brdf::Vec3 d{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
            m.points.push_back({d.x * radius, d.y * radius, d.z * radius});
            m.normals.push_back(d);
        }
    }
    for (std::size_t j = 0; j < stacks; ++j) {
        for (std::size_t i = 0; i < slices; ++i) {
            const std::size_t a = (j * slices) + i;
            const std::size_t b = (j * slices) + ((i + 1) % slices);
            if (j > 0) {
                m.triangles.push_back({a, b, a + slices});
            }
            if (j + 1 < stacks) {
                m.triangles.push_back({b, b + slices, a + slices});
            }
        }
    }
    return m;
}
// A cylinder's side, or an arc of it: its normals radial - turned inward for a hollow seen from inside (a quarter pipe).
ProbeMesh probe_arc(std::size_t sides, float from, float to, float radius, float length, bool inside)
{
    ProbeMesh m;
    for (std::size_t i = 0; i <= sides; ++i) {
        for (std::size_t k = 0; k < 2; ++k) {
            const float a = from + ((to - from) * static_cast<float>(i) / static_cast<float>(sides));
            const float sign = inside ? -1.0F : 1.0F;
            m.points.push_back({std::cos(a) * radius, std::sin(a) * radius, static_cast<float>(k) * length});
            m.normals.push_back({sign * std::cos(a), sign * std::sin(a), 0.0F});
        }
    }
    for (std::size_t i = 0; i < sides; ++i) {
        const std::size_t a = 2 * i;
        m.triangles.push_back({a, a + 2, a + 1});
        m.triangles.push_back({a + 1, a + 2, a + 3});
    }
    return m;
}
// A box whose corners' normals are the mean of their three faces' (55 degrees from each: kept as a smoothing).
ProbeMesh probe_box(float half)
{
    ProbeMesh m;
    for (std::size_t i = 0; i < 8; ++i) {
        const brdf::Vec3 c{(i & 1U) != 0 ? half : -half, (i & 2U) != 0 ? half : -half, (i & 4U) != 0 ? half : -half};
        m.points.push_back(c);
        m.normals.push_back(brdf::normalise(c));
    }
    constexpr std::array<std::array<std::size_t, 4>, 6> kQuads{{{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}}};
    for (const auto& q : kQuads) {
        m.triangles.push_back({core::at(q, 0), core::at(q, 1), core::at(q, 2)});
        m.triangles.push_back({core::at(q, 0), core::at(q, 2), core::at(q, 3)});
    }
    return m;
}
// Whether a ray meets one of the mesh's triangles (either face).
bool probe_stopped(const ProbeMesh& m, const brdf::Vec3& origin, const brdf::Vec3& direction)
{
    for (const auto& t : m.triangles) {
        const brdf::Vec3& a = core::at(m.points, core::at(t, 0));
        const brdf::Vec3 e1 = added(core::at(m.points, core::at(t, 1)), a, -1.0F);
        const brdf::Vec3 e2 = added(core::at(m.points, core::at(t, 2)), a, -1.0F);
        const brdf::Vec3 h = crossed(direction, e2);
        const float det = brdf::dot(e1, h);
        if (std::fabs(det) < 1.0e-12F) {
            continue;
        }
        const brdf::Vec3 s = added(origin, a, -1.0F);
        const float u = brdf::dot(s, h) / det;
        const brdf::Vec3 q = crossed(s, e1);
        const float v = brdf::dot(direction, q) / det;
        if (u < 0.0F || v < 0.0F || u + v > 1.0F) {
            continue;
        }
        if (brdf::dot(e2, q) / det > 1.0e-5F) {
            return true;
        }
    }
    return false;
}
// (round RAMP1) A point of a smooth surface as the rays take it - its shading normal and its lift - where the corners'
// normals describe a height over the lift's bound (rt_brdf.h kMostLift). Three ways, compared below; the renderer's is
// kCap (rt_brdf.h smooth_lift). kCap keeps the normal and cuts the lift: wedge rays the lift no longer carries over a
// big flat face meet it again. kBendFace turns the triangle's three normals back toward its face until its height
// fits, kBendPoint the point's own normal by the bound over its height: light and ray agree, and the shading steps at
// every edge between two such triangles (each turns toward its own face).
enum class OverBound : uint8_t { kUnbounded, kCap, kBendFace, kBendPoint };
struct SmoothPoint {
    brdf::Vec3 normal;
    float lift = 0.0F;
};
brdf::Vec3 toward_face(const brdf::Vec3& normal, const brdf::Vec3& face, float keep)
{
    return brdf::normalise(brdf::Vec3{face.x + ((normal.x - face.x) * keep), face.y + ((normal.y - face.y) * keep),
                          face.z + ((normal.z - face.z) * keep)});
}
SmoothPoint smooth_point(const brdf::Vec3& p, const brdf::Vec3& face, const std::array<brdf::Vec3, 3>& corners,
                                              const std::array<brdf::Vec3, 3>& normals, const std::array<float, 3>& weights,
                                              OverBound over = OverBound::kBendPoint)
{
    const auto shading = [&](const std::array<brdf::Vec3, 3>& from) {
        brdf::Vec3 sum{};
        for (std::size_t k = 0; k < 3; ++k) {
            const brdf::Vec3& n = core::at(from, k);
            const float w = core::at(weights, k) * (brdf::dot(n, face) < 0.0F ? -1.0F : 1.0F);
            sum = brdf::Vec3{sum.x + (n.x * w), sum.y + (n.y * w), sum.z + (n.z * w)};
        }
        return brdf::shading_normal(brdf::normalise(sum), face);
    };
    SmoothPoint out{.normal = shading(normals), .lift = brdf::smooth_height(p, face, corners, normals, weights)};
    if (over == OverBound::kUnbounded || !(out.lift > brdf::kMostLift)) {
        return out;
    }
    if (over == OverBound::kCap) {
        out.lift = brdf::kMostLift;
    } else if (over == OverBound::kBendPoint) {
        out.normal = toward_face(out.normal, face, brdf::kMostLift / out.lift);
        out.lift = brdf::kMostLift;
    }
    return out;
}
// (kBendFace, for the comparison: the triangle's normals turned back by the bound over its largest height - at its
// edges' middles and its own)
SmoothPoint smooth_point_by_face(const brdf::Vec3& p, const brdf::Vec3& face, const std::array<brdf::Vec3, 3>& corners,
                                                      const std::array<brdf::Vec3, 3>& normals, const std::array<float, 3>& weights)
{
    constexpr float kThird = 1.0F / 3.0F;
    constexpr std::array<std::array<float, 3>, 4> kPoints{
        {{0.5F, 0.5F, 0.0F}, {0.0F, 0.5F, 0.5F}, {0.5F, 0.0F, 0.5F}, {kThird, kThird, kThird}}};
    float most = 0.0F;
    for (const std::array<float, 3>& at : kPoints) {
        brdf::Vec3 q{};
        for (std::size_t k = 0; k < 3; ++k) {
            const brdf::Vec3& c = core::at(corners, k);
            q = brdf::Vec3{q.x + (c.x * core::at(at, k)), q.y + (c.y * core::at(at, k)), q.z + (c.z * core::at(at, k))};
        }
        most = std::max(most, brdf::smooth_height(q, face, corners, normals, at));
    }
    if (!(most > brdf::kMostLift)) {
        return smooth_point(p, face, corners, normals, weights, OverBound::kUnbounded);
    }
    std::array<brdf::Vec3, 3> turned{};
    for (std::size_t k = 0; k < 3; ++k) {
        const brdf::Vec3 raw = brdf::normalise(core::at(normals, k));
        const float side = brdf::dot(raw, face) < 0.0F ? -1.0F : 1.0F;
        core::at(turned, k) = toward_face(brdf::Vec3{side * raw.x, side * raw.y, side * raw.z}, face, brdf::kMostLift / most);
    }
    SmoothPoint out = smooth_point(p, face, corners, turned, weights, OverBound::kUnbounded);
    out.lift = std::min(out.lift, brdf::kMostLift);
    return out;
}
struct ProbeResult {
    int wedge = 0;         // rays in front of the shading normal and behind the triangle's plane
    int wedge_plain = 0;   // ... the mesh stops from the triangle's point
    int wedge_lifted = 0;  // ... and from the smooth surface over it
    int above = 0;         // rays above the triangle's plane
    int above_stopped = 0; // ... the mesh stops (the start not lifted: as before)
    int above_moved = 0;   // ... whose start ray_start moved (never)
    float most_lift = 0.0F;
    double error_old = 0.0; // against the sphere's own cosine: nothing behind the triangle's plane
    double error_new = 0.0; // the shading normal's cosine x the lifted ray's answer
    int errors = 0;
};
// `outward`: 1 a body seen from outside (its triangles turned away from its middle), -1 a hollow seen from inside.
// `sphere`: the mesh is one about the origin - the light against its own cosine.
ProbeResult probe(const ProbeMesh& m, float outward, bool sphere, OverBound over = OverBound::kCap)
{
    ProbeResult r;
    uint32_t seed = 12345;
    auto next = [&seed] {
        seed = (seed * 1664525U) + 1013904223U;
        return static_cast<float>(seed >> 8U) / 16777216.0F;
    };
    for (int sample = 0; sample < 40000; ++sample) {
        const auto& t = core::at(m.triangles, std::min(static_cast<std::size_t>(next() * static_cast<float>(m.triangles.size())), m.triangles.size() - 1));
        const std::array<brdf::Vec3, 3> corners{core::at(m.points, core::at(t, 0)), core::at(m.points, core::at(t, 1)), core::at(m.points, core::at(t, 2))};
        const std::array<brdf::Vec3, 3> normals{core::at(m.normals, core::at(t, 0)), core::at(m.normals, core::at(t, 1)), core::at(m.normals, core::at(t, 2))};
        float u = next();
        float v = next();
        if (u + v > 1.0F) {
            u = 1.0F - u;
            v = 1.0F - v;
        }
        const std::array<float, 3> weights{1.0F - u - v, u, v};
        brdf::Vec3 p{};
        for (std::size_t k = 0; k < 3; ++k) {
            p = added(p, core::at(corners, k), core::at(weights, k));
        }
        brdf::Vec3 face = brdf::normalise(crossed(added(core::at(corners, 1), core::at(corners, 0), -1.0F), added(core::at(corners, 2), core::at(corners, 0), -1.0F)));
        const brdf::Vec3 middle{p.x, p.y, sphere ? p.z : 0.0F}; // (an arc's axis is z)
        if (brdf::dot(face, middle) * outward < 0.0F) {
            face = {-face.x, -face.y, -face.z};
        }
        const SmoothPoint at = over == OverBound::kBendFace
                                         ? smooth_point_by_face(p, face, corners, normals, weights)
                                         : smooth_point(p, face, corners, normals, weights, over);
        const brdf::Vec3 n = at.normal;
        const float lift = at.lift;
        r.most_lift = std::max(r.most_lift, lift);
        brdf::Vec3 d{};
        do {
            d = brdf::normalise({(next() * 2.0F) - 1.0F, (next() * 2.0F) - 1.0F, (next() * 2.0F) - 1.0F});
        } while (!(brdf::dot(d, n) > 0.02F));
        const brdf::Vec3 start = added(p, face, 1.0e-3F);
        const brdf::Vec3 lifted = brdf::ray_start(start, face, lift, d);
        const bool behind = !(brdf::dot(d, face) > 0.0F);
        const bool stopped = probe_stopped(m, lifted, d);
        if (behind) {
            ++r.wedge;
            r.wedge_plain += probe_stopped(m, start, d) ? 1 : 0;
            r.wedge_lifted += stopped ? 1 : 0;
        } else {
            ++r.above;
            r.above_stopped += stopped ? 1 : 0;
            r.above_moved += lifted.x != start.x || lifted.y != start.y || lifted.z != start.z ? 1 : 0;
        }
        if (sphere) {
            const float truth = std::max(brdf::dot(brdf::normalise(p), d), 0.0F);
            const float before = behind ? 0.0F : brdf::dot(n, d);
            const float now = stopped ? 0.0F : brdf::dot(n, d);
            r.error_old += static_cast<double>(std::fabs(before - truth));
            r.error_new += static_cast<double>(std::fabs(now - truth));
            ++r.errors;
        }
    }
    return r;
}
// The largest step in the shading normal across the mesh's shared edges (degrees): each edge's quarter points as its two
// triangles shade them.
float edge_step(const ProbeMesh& m, OverBound over)
{
    float most = 0.0F;
    const auto shade = [&](const std::array<std::size_t, 3>& t, std::size_t from, float along) {
        const std::array<brdf::Vec3, 3> corners{core::at(m.points, core::at(t, 0)), core::at(m.points, core::at(t, 1)), core::at(m.points, core::at(t, 2))};
        const std::array<brdf::Vec3, 3> normals{core::at(m.normals, core::at(t, 0)), core::at(m.normals, core::at(t, 1)), core::at(m.normals, core::at(t, 2))};
        std::array<float, 3> weights{};
        core::at(weights, from) = 1.0F - along;
        core::at(weights, (from + 1) % 3) = along;
        brdf::Vec3 p{};
        for (std::size_t k = 0; k < 3; ++k) {
            p = added(p, core::at(corners, k), core::at(weights, k));
        }
        brdf::Vec3 face = brdf::normalise(crossed(added(core::at(corners, 1), core::at(corners, 0), -1.0F), added(core::at(corners, 2), core::at(corners, 0), -1.0F)));
        if (brdf::dot(face, p) < 0.0F) {
            face = {-face.x, -face.y, -face.z};
        }
        return over == OverBound::kBendFace ? smooth_point_by_face(p, face, corners, normals, weights).normal
                                                  : smooth_point(p, face, corners, normals, weights, over).normal;
    };
    for (std::size_t one = 0; one < m.triangles.size(); ++one) {
        for (std::size_t two = one + 1; two < m.triangles.size(); ++two) {
            for (std::size_t s1 = 0; s1 < 3; ++s1) {
                for (std::size_t s2 = 0; s2 < 3; ++s2) {
                    const auto& a = core::at(m.triangles, one);
                    const auto& b = core::at(m.triangles, two);
                    if (core::at(a, s1) != core::at(b, (s2 + 1) % 3) || core::at(a, (s1 + 1) % 3) != core::at(b, s2)) {
                        continue;
                    }
                    for (const float along : {0.25F, 0.5F, 0.75F}) {
                        const float cosine = std::clamp(brdf::dot(shade(a, s1, along), shade(b, s2, 1.0F - along)), -1.0F, 1.0F);
                        most = std::max(most, std::acos(cosine) * 180.0F / brdf::kPi);
                    }
                }
            }
        }
    }
    return most;
}
std::string percent(int part, int whole) { return std::to_string(whole > 0 ? 100.0 * part / whole : 0.0) + " %"; }
void check_smooth_surface()
{
    // a flat-shaded triangle and a corner normal lying in the surface: no lift
    const std::array<brdf::Vec3, 3> corners{{{0.0F, 0.0F, 0.0F}, {4.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 4.0F}}};
    const brdf::Vec3 up{0.0F, 1.0F, 0.0F};
    const std::array<float, 3> middle{1.0F / 3.0F, 1.0F / 3.0F, 1.0F / 3.0F};
    const brdf::Vec3 centre{4.0F / 3.0F, 0.0F, 4.0F / 3.0F};
    expect(brdf::smooth_lift(centre, up, corners, {up, up, up}, middle) == 0.0F, "a flat-shaded triangle has no lift");
    expect(brdf::smooth_lift(centre, up, corners, {{{1.0F, 0.0F, 0.0F}, {-1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}}}, middle) == 0.0F,
           "corner normals lying in the surface (no smoothing of it) lift nothing");
    const brdf::Vec3 out0 = brdf::normalise({-1.0F, 2.0F, -1.0F});
    const brdf::Vec3 out1 = brdf::normalise({1.0F, 2.0F, 0.0F});
    const brdf::Vec3 out2 = brdf::normalise({0.0F, 2.0F, 1.0F});
    const float bulge = brdf::smooth_lift(centre, up, corners, {out0, out1, out2}, middle);
    expect(bulge > 0.1F && bulge < 1.5F, "normals leaning outward (a bulge) lift the point: " + std::to_string(bulge) + " over a triangle 4 wide");
    expect(brdf::smooth_lift(centre, up, corners, {{{-out0.x, out0.y, -out0.z}, {-out1.x, out1.y, -out1.z}, {-out2.x, out2.y, -out2.z}}}, middle) == 0.0F,
           "normals leaning inward (a hollow) lift nothing");
    expect(brdf::smooth_lift(core::at(corners, 1), up, corners, {out0, out1, out2}, {0.0F, 1.0F, 0.0F}) == 0.0F, "no lift at a corner itself");

    const ProbeResult coarse = probe(probe_sphere(12, 8, 10.0F), 1.0F, true);
    expect(coarse.wedge > 1000 && coarse.wedge_plain * 100 >= coarse.wedge * 95,
           "a 12 x 8 sphere: of its rays behind the triangle's plane and in front of the shading normal (" + std::to_string(coarse.wedge) +
               " of 40000) the sphere's own triangles stop " + percent(coarse.wedge_plain, coarse.wedge) + " from the triangle's point");
    expect(coarse.wedge_lifted == 0, "... and " + percent(coarse.wedge_lifted, coarse.wedge) + " from the smooth surface over it (lift at most " +
                                         std::to_string(coarse.most_lift) + " on a radius of 10)");
    expect(coarse.above_stopped == 0 && coarse.above_moved == 0, "... a ray above the triangle's plane starts where it did and meets nothing");
    const double old_error = coarse.error_old / coarse.errors;
    const double new_error = coarse.error_new / coarse.errors;
    expect(new_error * 20.0 < old_error, "... a distant lamp's light against the sphere's own cosine: mean error " + std::to_string(old_error) +
                                             " with the light cut at the triangle's plane, " + std::to_string(new_error) + " now");
    const ProbeResult rough = probe(probe_sphere(6, 4, 10.0F), 1.0F, true);
    expect(rough.wedge_lifted == 0 && rough.above_stopped == 0 && rough.error_new * 20.0 < rough.error_old,
           "a 6 x 4 sphere: " + percent(rough.wedge, rough.wedge + rough.above) + " of its rays in the wedge, none stopped from the smooth surface (" +
               percent(rough.wedge_plain, rough.wedge) + " from the triangle's point); mean error " + std::to_string(rough.error_old / rough.errors) +
               " before, " + std::to_string(rough.error_new / rough.errors) + " now");
    const ProbeResult leg = probe(probe_arc(8, 0.0F, 2.0F * brdf::kPi, 4.0F, 30.0F, false), 1.0F, false);
    expect(leg.wedge > 1000 && leg.wedge_lifted == 0 && leg.wedge_plain * 100 >= leg.wedge * 95 && leg.above_stopped == 0,
           "an 8-sided cylinder (a leg): the wedge's rays stopped " + percent(leg.wedge_plain, leg.wedge) + " from the triangle's point, " +
               percent(leg.wedge_lifted, leg.wedge) + " from the smooth surface");
    const ProbeResult pipe = probe(probe_arc(8, 0.0F, brdf::kPi * 0.5F, 100.0F, 200.0F, true), -1.0F, false);
    expect(pipe.wedge > 100 && pipe.most_lift == 0.0F && pipe.wedge_lifted * 1000 >= pipe.wedge * 995,
           "a quarter pipe seen from inside (a hollow sheet): no lift, every ray behind a strip's plane (" + std::to_string(pipe.wedge) +
               ") the sheet's to stop: " + percent(pipe.wedge_lifted, pipe.wedge) + " stopped");
    const ProbeResult back = probe(probe_arc(8, 0.0F, brdf::kPi * 0.5F, 100.0F, 200.0F, false), 1.0F, false);
    expect(back.wedge > 100 && back.wedge_lifted == 0 && back.above_stopped == 0,
           "the same sheet's rounded side: the wedge's rays pass over the next strip (" + percent(back.wedge_plain, back.wedge) + " stopped from the triangle's point, " +
               percent(back.wedge_lifted, back.wedge) + " from the smooth surface)");
    // (round RAMP1) normals that describe more than the lift's bound (rt_brdf.h smooth_point): the three ways compared
    // on a box 100 wide with averaged corner normals and on a coarse sphere of radius 150 - the wedge's rays the mesh
    // stops, the light's error against the sphere's own cosine, and the step in the shading normal across the
    // triangles' shared edges
    const ProbeMesh big_box = probe_box(50.0F);
    const ProbeMesh big_sphere = probe_sphere(8, 6, 150.0F);
    constexpr std::array<std::pair<OverBound, const char*>, 4> kWays{{{OverBound::kUnbounded, "unbounded"},
                                                                           {OverBound::kCap, "lift cut"},
                                                                           {OverBound::kBendFace, "normals turned, a face"},
                                                                           {OverBound::kBendPoint, "normal turned, a point"}}};
    std::array<ProbeResult, kWays.size()> boxes{};
    std::array<ProbeResult, kWays.size()> spheres{};
    std::array<float, kWays.size()> box_step{};
    std::array<float, kWays.size()> sphere_step{};
    for (std::size_t way = 0; way < kWays.size(); ++way) {
        core::at(boxes, way) = probe(big_box, 1.0F, true, core::at(kWays, way).first);
        core::at(spheres, way) = probe(big_sphere, 1.0F, true, core::at(kWays, way).first);
        core::at(box_step, way) = edge_step(big_box, core::at(kWays, way).first);
        core::at(sphere_step, way) = edge_step(big_sphere, core::at(kWays, way).first);
        const ProbeResult& box = core::at(boxes, way);
        const ProbeResult& ball = core::at(spheres, way);
        std::printf("  over the bound, %-23s box: lift %5.1f, wedge %5d rays, %5.1f %% stopped, edge step %5.1f deg | sphere: lift "
                    "%5.1f, wedge %5d, %5.1f %% stopped, light's error %.4f, edge step %5.1f deg\n",
                    core::at(kWays, way).second, static_cast<double>(box.most_lift), box.wedge,
                    box.wedge > 0 ? 100.0 * box.wedge_lifted / box.wedge : 0.0, static_cast<double>(core::at(box_step, way)),
                    static_cast<double>(ball.most_lift), ball.wedge, ball.wedge > 0 ? 100.0 * ball.wedge_lifted / ball.wedge : 0.0,
                    ball.error_new / ball.errors, static_cast<double>(core::at(sphere_step, way)));
    }
    const ProbeResult& box = core::at(boxes, 1);
    const ProbeResult& ball = core::at(spheres, 1);
    expect(box.most_lift == brdf::kMostLift && box.wedge_lifted * 3 < box.wedge_plain && box.above_stopped == 0 && box.above_moved == 0,
           "a box 100 wide with averaged corner normals (normals 45 degrees and more off big flat faces): the ray starts " +
               std::to_string(box.most_lift) + " over a face and no further - " + percent(box.wedge_lifted, box.wedge) +
               " of the wedge's rays meet the box again (" + percent(box.wedge_plain, box.wedge) +
               " from the triangle's point), none above the face touched");
    expect(ball.most_lift == brdf::kMostLift && ball.wedge_lifted * 100 <= ball.wedge &&
               std::fabs((ball.error_new / ball.errors) - (core::at(spheres, 0).error_new / core::at(spheres, 0).errors)) < 0.001,
           "a coarse sphere of radius 150 (its normals its own, " + std::to_string(core::at(spheres, 0).most_lift) +
               " over a face): with the lift cut " + percent(ball.wedge_lifted, ball.wedge) + " of the wedge's rays meet it again, the light as unbounded");
    expect(core::at(sphere_step, 1) < 0.01F && core::at(sphere_step, 3) > 10.0F && core::at(sphere_step, 2) > 10.0F,
           "... its shading continuous across its edges; with the normals turned back to fit the bound it steps by " +
               std::to_string(core::at(sphere_step, 3)) + " degrees (a point's) / " + std::to_string(core::at(sphere_step, 2)) + " (a face's)");
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    if (argc > 1 && std::string(core::at(std::span<char*>(argv, static_cast<std::size_t>(argc)), 1)) == "--table") {
        print_table();
        return 0;
    }
    check_table_dfg();
    check_fresnel();
    check_furnace();
    check_direct_parts();
    check_sheen();
    check_hair();
    check_table();
    check_shading_normal();
    check_smooth_surface();
    std::printf("%d passed, %d failed\n", g_passes, g_failures);
    return g_failures == 0 ? 0 : 1;
}
