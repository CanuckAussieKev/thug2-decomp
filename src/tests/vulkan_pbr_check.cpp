// NOT ORIGINAL - thug2_vulkan_pbr_check.exe: the Vulkan Gpu's per-pixel lighting and material kinds ([Graphics]
// rt_pbr, gpu_vulkan/vulkan_surface.h; the shaders ff_shaders.cpp writes) tried on this machine against the same light worked
// out on the processor, pixel by pixel.
//
// A quad is drawn through render::Gpu with the game's single-texture material shader (kTextureVertexX4) into a 16-bit
// float target and read back; the processor ray-casts each pixel's centre (Direct3D 9's: the backend's half-pixel
// shift) onto the quad and computes the same formulas: the texture's kind's roughness and F0 (rt_material_table.h) with
// the quad's normal, Direct3D 9's diffuse lighting per pixel (lit) or the bake as the environment's light (baked), GGX
// specular. Pixels a texel edge or the quad's
// edge passes near (point sampling would pick either side) are left out. Cases:
//   - lit by a directional light: a quad facing the camera, one turned 35 / 20 degrees, its texture
//     coordinates mirrored in u, rotated 90 degrees, and both mirrored; metal, glass (the smoothest: roughness 0);
//   - baked (vertex colours, the sun given by rt::set_sun_override): sunlit and in the bake's shade;
//   - a vertex format without normals (the triangle's own normal from the screen derivatives);
//   - texture coordinates that don't change, a texture with no kind (objects lit per pixel, as painted);
//   - rt_pbr off: the original's shader - the same picture as Direct3D 9's vertex lighting, no specular;
//   - every pixel of every case finite (no NaN or infinity), validation (and synchronization validation) messages 0;
//   - (added for the characters) a character model's texture (TextureKind::model) that shows skin, cloth, denim, hair
//     (strands along u and along v): the same quad lit from the front and from behind, each pixel against the
//     processor's skin, sheen and hair highlight; the same kinds on the world's textures: the plain light model.
//   thug2_vulkan_pbr_check [--device N] [--display N] [--no-validation] [--perf]
// --perf also times a full-screen layer at 1920 x 1080 with the setting off and on (reported, not checked).
// Exit code: 0 when every check passed, 1 when one failed, 2 when this machine has no Vulkan for this process.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <chrono>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/parse_number.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/material_kinds.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_material_table.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_surface_class.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "gpu_vulkan/vulkan_surface.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

using render::GpuRenderState;
using render::GpuSamplerState;
using render::GpuStageState;
using render::GpuSurface;
using render::GpuTexture;
namespace value = render::gpu_value;
namespace vk = render::vulkan;
using Vec3 = std::array<float, 3>;
using render::rt::MaterialKind;

constexpr int kWindowSize = 128;
constexpr uint32_t kSize = 256;
constexpr int kBitsPerByte = 8;
constexpr std::size_t kHalfPixelBytes = 8;
constexpr uint32_t kHighByte = 8;
constexpr uint32_t kByteMask = 0xFF;
constexpr uint16_t kHalfSign = 0x8000;
constexpr uint32_t kTexels = 8; // the texture's side
constexpr float kFov = 1.7320508F; // 1 / tan(30 degrees)
constexpr float kNear = 1.0F;
constexpr float kFar = 100.0F;
constexpr float kDepth = 5.0F;
constexpr float kHalf = 1.6F; // the quad's half size
constexpr float kEdgeMargin = 0.03F;  // (of the quad: pixels nearer its edge left out)
constexpr float kTexelMargin = 0.06F; // (of a texel: pixels nearer a texel edge left out)
constexpr float kPi = 3.14159265F;
constexpr float kByteMax = 255.0F;
constexpr uint8_t kHalfAlpha = 128;      // (the game's doubled alpha: 1)
constexpr float kTwo = 2.0F;
constexpr float kLeastDet = 1.0e-8F;
constexpr std::size_t kLights = 8;
constexpr std::size_t kLeastJudged = 10000;
constexpr std::size_t kLeastChanged = 1000;
constexpr uint32_t kRedShift = 16;
constexpr uint32_t kGreenShift = 8;
constexpr uint32_t kRgbMask = 0x00FFFFFFU;
constexpr std::size_t kCornerCount = 6;
constexpr std::size_t kMatrixFloats = 16;
constexpr float kMid = 0.5F;
constexpr float kRedBase = 0.35F;
constexpr float kRedStep = 0.07F;
constexpr float kGreen = 0.55F;
constexpr float kBlueBase = 0.3F;
constexpr float kBlueStep = 0.06F;
constexpr std::array<float, 2> kConstantUv{0.3F, 0.6F};
constexpr Vec3 kLuma{0.2126F, 0.7152F, 0.0722F};
constexpr float kTolerance = 3.0e-3F;       // a pixel's largest difference (16-bit floats, interpolation)
constexpr float kWorstTolerance = 0.02F;    // the worst pixel's
constexpr double kShareWithin = 0.995;      // the pixels within kTolerance
constexpr uint32_t kFvfPosition = 0x002;
constexpr uint32_t kFvfNormal = 0x010;
constexpr uint32_t kFvfDiffuse = 0x040;
constexpr uint32_t kFvfTex1 = 0x100;
constexpr std::string_view kShader = "ps.1.1\ntex t0\nmul r0.rgb,t0,c0\n+mul_x2 r0.a,v0.a,t0.a\nmul_x4 r0.rgb,v0,r0\n";

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
    bool perf = false;
};

Options read_options(std::span<char*> arguments)
{
    Options options;
    for (size_t i = 1; i < arguments.size(); ++i) {
        const std::string_view argument = core::at(arguments, i);
        const bool has_value = i + 1 < arguments.size();
        if (argument == "--no-validation") {
            options.validation = false;
        } else if (argument == "--perf") {
            options.perf = true;
        } else if (argument == "--device" && has_value) {
            options.device = text::to_int(core::at(arguments, ++i));
        } else if (argument == "--display" && has_value) {
            options.display = text::to_int(core::at(arguments, ++i));
        }
    }
    return options;
}

int& validation_messages()
{
    static int count = 0;
    return count;
}

void print_line(const std::string& line)
{
    if (line.starts_with("validation ")) {
        ++validation_messages();
    }
    text::print("  %s\n", line.c_str());
}

struct Tally {
    int passed = 0;
    int failed = 0;
    void check(bool ok, const std::string& what)
    {
        if (ok) {
            ++passed;
        } else {
            ++failed;
        }
        text::print("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    }
};

float from_half(uint16_t bits)
{
    constexpr uint32_t kMantissaBits = 10;
    constexpr uint32_t kExponentMask = 0x1F;
    constexpr uint32_t kMantissaMask = 0x3FF;
    constexpr uint32_t kImplicitOne = 0x400;
    constexpr int kSmallestPower = -24;
    constexpr int kPowerBias = 25;
    const uint32_t exponent = (static_cast<uint32_t>(bits) >> kMantissaBits) & kExponentMask;
    const uint32_t mantissa = bits & kMantissaMask;
    float magnitude = 0.0F;
    if (exponent == 0) {
        magnitude = std::ldexp(static_cast<float>(mantissa), kSmallestPower);
    } else if (exponent == kExponentMask) {
        magnitude = mantissa == 0 ? std::numeric_limits<float>::infinity() : std::numeric_limits<float>::quiet_NaN();
    } else {
        magnitude = std::ldexp(static_cast<float>(mantissa + kImplicitOne), static_cast<int>(exponent) - kPowerBias);
    }
    return (bits & kHalfSign) != 0 ? -magnitude : magnitude;
}

// --- vectors ----------------------------------------------------------------------------------------------------------

Vec3 add(const Vec3& one, const Vec3& other)
{
    return {core::at(one, 0) + core::at(other, 0), core::at(one, 1) + core::at(other, 1), core::at(one, 2) + core::at(other, 2)};
}
Vec3 sub(const Vec3& one, const Vec3& other)
{
    return {core::at(one, 0) - core::at(other, 0), core::at(one, 1) - core::at(other, 1), core::at(one, 2) - core::at(other, 2)};
}
Vec3 scale(const Vec3& vec, float by) { return {core::at(vec, 0) * by, core::at(vec, 1) * by, core::at(vec, 2) * by}; }
float dot(const Vec3& one, const Vec3& other)
{
    return (core::at(one, 0) * core::at(other, 0)) + (core::at(one, 1) * core::at(other, 1)) + (core::at(one, 2) * core::at(other, 2));
}
Vec3 cross(const Vec3& one, const Vec3& other)
{
    return {(core::at(one, 1) * core::at(other, 2)) - (core::at(one, 2) * core::at(other, 1)),
            (core::at(one, 2) * core::at(other, 0)) - (core::at(one, 0) * core::at(other, 2)),
            (core::at(one, 0) * core::at(other, 1)) - (core::at(one, 1) * core::at(other, 0))};
}
Vec3 normalise(const Vec3& vec)
{
    const float length = std::sqrt(dot(vec, vec));
    return length > 0.0F ? scale(vec, 1.0F / length) : vec;
}
float clamp01(float value) { return std::clamp(value, 0.0F, 1.0F); }
// A colour as an 8-bit channel holds it (the vertex colours, the ambient, the texture).
float as_byte(float value) { return std::round(clamp01(value) * kByteMax) / kByteMax; }
Vec3 as_bytes(const Vec3& vec) { return {as_byte(core::at(vec, 0)), as_byte(core::at(vec, 1)), as_byte(core::at(vec, 2))}; }

// --- the scene --------------------------------------------------------------------------------------------------------

// The quad: P = corner + s edge_u + t edge_v (s, t in 0 - 1); its texture coordinates uv = uv0 + s duv_s + t duv_t.
struct Quad {
    Vec3 corner{};
    Vec3 edge_s{};
    Vec3 edge_t{};
    std::array<float, 2> uv0{};
    std::array<float, 2> duv_s{};
    std::array<float, 2> duv_t{};
};

enum class Mapping : uint8_t { kPlain, kMirrored, kRotated, kBoth, kConstant };

Quad make_quad(float yaw, float pitch, Mapping mapping)
{
    const auto turn = [yaw, pitch](const Vec3& vec) {
        const Vec3 yawed{(core::at(vec, 0) * std::cos(yaw)) + (core::at(vec, 2) * std::sin(yaw)), core::at(vec, 1),
                         (-core::at(vec, 0) * std::sin(yaw)) + (core::at(vec, 2) * std::cos(yaw))};
        return Vec3{core::at(yawed, 0), (core::at(yawed, 1) * std::cos(pitch)) - (core::at(yawed, 2) * std::sin(pitch)),
                    (core::at(yawed, 1) * std::sin(pitch)) + (core::at(yawed, 2) * std::cos(pitch))};
    };
    Quad quad;
    const Vec3 centre{0.0F, 0.0F, kDepth};
    quad.edge_s = turn({kTwo * kHalf, 0.0F, 0.0F});
    quad.edge_t = turn({0.0F, -kTwo * kHalf, 0.0F}); // (t down the screen, as v down a texture)
    quad.corner = sub(centre, scale(add(quad.edge_s, quad.edge_t), kMid));
    switch (mapping) {
    case Mapping::kPlain:
        quad.uv0 = {0.0F, 0.0F}, quad.duv_s = {1.0F, 0.0F}, quad.duv_t = {0.0F, 1.0F};
        break;
    case Mapping::kMirrored:
        quad.uv0 = {1.0F, 0.0F}, quad.duv_s = {-1.0F, 0.0F}, quad.duv_t = {0.0F, 1.0F};
        break;
    case Mapping::kRotated:
        quad.uv0 = {0.0F, 1.0F}, quad.duv_s = {0.0F, -1.0F}, quad.duv_t = {1.0F, 0.0F};
        break;
    case Mapping::kBoth:
        quad.uv0 = {1.0F, 1.0F}, quad.duv_s = {-1.0F, 0.0F}, quad.duv_t = {0.0F, -1.0F};
        break;
    case Mapping::kConstant:
        quad.uv0 = kConstantUv, quad.duv_s = {0.0F, 0.0F}, quad.duv_t = {0.0F, 0.0F};
        break;
    }
    return quad;
}

Vec3 quad_normal(const Quad& quad)
{
    Vec3 normal = normalise(cross(quad.edge_s, quad.edge_t));
    if (dot(normal, quad.corner) > 0.0F) { // toward the eye
        normal = scale(normal, -1.0F);
    }
    return normal;
}

// The texture's texels: the colour varied.
Vec3 texel_at(uint32_t column, uint32_t row)
{
    return as_bytes({kRedBase + (kRedStep * static_cast<float>(column)), kGreen, kBlueBase + (kBlueStep * static_cast<float>(row))});
}

// The colour whose light is the texels' mean light: what the texture gives a surface as an environment map (engine/gfx/
// rt_scene.h Material::painted_reflection).
Vec3 mean_texel()
{
    Vec3 mean{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        double light = 0.0;
        for (uint32_t texel = 0; texel < kTexels * kTexels; ++texel) {
            const Vec3 shown = texel_at(texel % kTexels, texel / kTexels);
            light += render::rt::linear_from_display(static_cast<double>(core::at(shown, channel)));
        }
        mean.at(channel) = static_cast<float>(render::rt::display_from_linear(light / (kTexels * kTexels)));
    }
    return as_bytes(mean);
}

struct Light {
    Vec3 toward{}; // camera space (the view is the identity)
    Vec3 colour{};
};

struct Case {
    std::string name;
    float yaw = 0.0F;
    float pitch = 0.0F;
    Mapping mapping = Mapping::kPlain;
    bool lit = true;      // lighting on (objects), else the bake
    bool normals = true;  // the vertex format has normals
    bool known = true;    // the texture has a material kind
    bool pbr = true;      // rt_pbr on
    Vec3 bake{0.45F, 0.42F, 0.4F}; // the vertex colour
    // (added for the characters) the light; what the texture shows, whether it is a character model's, its strands' way
    Light light{};
    MaterialKind kind = MaterialKind::kConcreteSmooth;
    bool model = false;
    bool strands_u = false;
    // (round SKIN) a shine mask's coat on the draw (Gpu::set_surface_coat: its strength, its mask passes packed -
    // rt_surface_class.h surface_coat); 0: none
    float coat = 0.0F;
    uint32_t coat_masks = 0;
    // (round VCOLOUR) the vertex colour the material's colour (Gpu::set_own_colour - engine/gfx/rt_own_colour.h)
    bool own_colour = false;
    bool environment = false; // the stage sampled along the reflection vector: a painted reflection
    bool pane = false;        // ... on a pane light passes: not its colour (rt_surface_class.h paints_reflection)
};

constexpr Vec3 kAmbient{0.15F, 0.15F, 0.18F};
constexpr Vec3 kMaterialAmbient{0.8F, 0.8F, 0.8F};
// (unit vectors: normalised by hand)
constexpr Light kLight{.toward = {-0.5014059F, 0.6016871F, -0.6217433F}, .colour = {0.9F, 0.85F, 0.8F}};
constexpr Vec3 kSunToward{0.4056161F, 0.7605302F, -0.5070201F};

// (added for the characters) The case's light: its own, else kLight.
const Light& light_of(const Case& test)
{
    return dot(test.light.toward, test.light.toward) > 0.0F ? test.light : kLight;
}

// The colour the processor expects at a pixel, or false where the pixel isn't judged (off the quad, near an edge).
bool expected(const Case& given, const Quad& quad, uint32_t px, uint32_t py, Vec3* out)
{
    Case test = given;
    test.bake = as_bytes(given.bake);
    const Vec3 ambient = as_bytes(kAmbient);
    const float ndc_x = ((kTwo * static_cast<float>(px)) / static_cast<float>(kSize)) - 1.0F;
    const float ndc_y = 1.0F - ((kTwo * static_cast<float>(py)) / static_cast<float>(kSize));
    const Vec3 ray{ndc_x / kFov, ndc_y / kFov, 1.0F};
    // lambda ray = corner + s edge_s + t edge_t: Cramer's rule
    const Vec3 neg_s = scale(quad.edge_s, -1.0F);
    const Vec3 neg_t = scale(quad.edge_t, -1.0F);
    const float det = dot(ray, cross(neg_s, neg_t));
    if (std::fabs(det) < kLeastDet) {
        return false;
    }
    const float along_s = dot(ray, cross(quad.corner, neg_t)) / det;
    const float along_t = dot(ray, cross(neg_s, quad.corner)) / det;
    const float lambda = dot(quad.corner, cross(neg_s, neg_t)) / det;
    if (along_s < kEdgeMargin || along_s > 1.0F - kEdgeMargin || along_t < kEdgeMargin || along_t > 1.0F - kEdgeMargin ||
        lambda <= 0.0F) {
        return false;
    }
    const Vec3 point = scale(ray, lambda);
    const float u_at = core::at(quad.uv0, 0) + (along_s * core::at(quad.duv_s, 0)) + (along_t * core::at(quad.duv_t, 0));
    const float v_at = core::at(quad.uv0, 1) + (along_s * core::at(quad.duv_s, 1)) + (along_t * core::at(quad.duv_t, 1));
    const float tu = u_at * static_cast<float>(kTexels);
    const float tv = v_at * static_cast<float>(kTexels);
    const float fu = tu - std::floor(tu);
    const float fv = tv - std::floor(tv);
    if (fu < kTexelMargin || fu > 1.0F - kTexelMargin || fv < kTexelMargin || fv > 1.0F - kTexelMargin) {
        return false;
    }
    const auto column = static_cast<uint32_t>(std::clamp(tu, 0.0F, static_cast<float>(kTexels - 1)));
    const auto row = static_cast<uint32_t>(std::clamp(tv, 0.0F, static_cast<float>(kTexels - 1)));
    const Vec3 environment = test.pane ? Vec3{} : mean_texel();
    const Vec3 texel = test.environment ? environment : texel_at(column, row);
    const Vec3 geo = quad_normal(quad);
    // (round M) the material table's: a texture without a kind is painted
    const MaterialKind kind = test.known ? test.kind : MaterialKind::kPainted;
    // (round M - ff_shaders.cpp surface_finish with rt_brdf.h's twin) the program's albedo under white light (t0 x c0
    // (0.5) x 0.5 x 4), decoded; the light model; the result encoded for this display-referred target and clamped
    namespace brdf = render::rt::brdf;
    const auto v3 = [](const Vec3& a) { return brdf::Vec3{a.at(0), a.at(1), a.at(2)}; };
    const auto lin = [](const Vec3& a) {
        return brdf::Rgb{render::rt::linear_from_display(clamp01(a.at(0))), render::rt::linear_from_display(clamp01(a.at(1))),
                         render::rt::linear_from_display(clamp01(a.at(2)))};
    };
    const Vec3 view = normalise(scale(point, -1.0F));
    if (!test.pbr) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const float nl = std::max(dot(geo, light_of(test).toward), 0.0F);
            const float v0 = test.lit ? clamp01((kMaterialAmbient.at(channel) * ambient.at(channel)) +
                                                (test.bake.at(channel) * light_of(test).colour.at(channel) * nl))
                                      : test.bake.at(channel);
            out->at(channel) = clamp01(kTwo * texel.at(channel) * v0);
        }
        return true;
    }
    // (round VCOLOUR - ff_key.h kSurfaceOwnColour) the program run with the vertex colour in the neutral's place: the
    // colour under the neutral x 2 x the vertex colour
    Vec3 painted = texel;
    if (test.own_colour) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            painted.at(channel) = clamp01(kTwo * texel.at(channel) * test.bake.at(channel));
        }
    }
    const brdf::Rgb albedo = lin(painted);
    const bool metal = render::rt::material_is_metal(kind);
    brdf::Material m;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        core::at(m.albedo, channel) = metal ? 0.0F : core::at(albedo, channel);
        core::at(m.f0, channel) = metal ? core::at(albedo, channel) : std::get<0>(render::rt::material_f0(kind));
    }
    m.roughness = render::rt::material_values(kind).roughness;
    if (test.coat > 0.0F && test.pbr) {
        // (round SKIN - ff_shaders.cpp surface_coat_layer, the rays' hit_coat_share) the lacquer laid by its share: the
        // strength x each mask pass's alpha - the texture's (stage 0: kHalfAlpha), x 2 x the vertex alpha (128) unless the
        // texel's alone - or 1 - it
        float share = std::clamp(test.coat, 0.0F, 1.0F);
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t mask = (test.coat_masks >> (render::rt::kCoatMaskBits * k)) & ((1U << render::rt::kCoatMaskBits) - 1U);
            const uint32_t mask_kind = mask & 3U;
            if (mask_kind == 0) {
                continue;
            }
            float a = static_cast<float>(kHalfAlpha) / kByteMax;
            if ((mask & render::rt::kCoatMaskTexelAlpha) == 0U) {
                a = std::clamp(a * kTwo * (static_cast<float>(kHalfAlpha) / kByteMax), 0.0F, 1.0F); // (argb: alpha 128)
            }
            share *= mask_kind == render::rt::kMaskClear ? 1.0F - a : a;
        }
        const float lacquer_f0 = std::get<0>(render::rt::material_f0(render::rt::MaterialKind::kLacquer));
        const float lacquer_rough = render::rt::material_values(render::rt::MaterialKind::kLacquer).roughness;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            core::at(m.f0, channel) += (lacquer_f0 - core::at(m.f0, channel)) * share;
        }
        m.roughness += (lacquer_rough - m.roughness) * share;
        for (std::size_t channel = 0; channel < 3;
             ++channel) { // (where it lies on a bare metal, the colour is a diffuse one)
            core::at(m.albedo, channel) = metal ? core::at(albedo, channel) * share : core::at(m.albedo, channel);
        }
    }
    // (added for the characters) a character model's cloth has its sheen, its hair its fibres
    if (test.model && test.lit && (kind == MaterialKind::kCloth || kind == MaterialKind::kDenim)) {
        const render::rt::MaterialValues& values = render::rt::material_values(kind);
        m.sheen = values.sheen;
        m.sheen_roughness = values.sheen_roughness;
    }
    const brdf::Vec3 n = v3(geo);
    const brdf::Vec3 v = v3(view);
    const float nv = std::max(brdf::dot(n, v), brdf::kLeastCosine);
    brdf::Rgb radiance{};
    if (test.lit) {
        const brdf::Rgb base = lin(Vec3{kMaterialAmbient.at(0) * ambient.at(0), kMaterialAmbient.at(1) * ambient.at(1),
                                        kMaterialAmbient.at(2) * ambient.at(2)});
        radiance = brdf::ambient(m, nv, base, base);
        // (round ALBEDO: one albedo definition - the draw's diffuse colour, the vertex colour here, is never the albedo)
        const brdf::Material lit = m;
        const Light& light = light_of(test);
        const brdf::Rgb colour = lin(light.colour);
        brdf::Rgb one{};
        if (test.model && kind == MaterialKind::kHair) {
            const float area = dot(geo, cross(quad.edge_s, quad.edge_t));
            const Vec3 grad_s = scale(cross(quad.edge_t, geo), 1.0F / area);
            const Vec3 grad_t = scale(cross(geo, quad.edge_s), 1.0F / area);
            const Vec3 along_u = add(scale(grad_s, core::at(quad.duv_s, 0)), scale(grad_t, core::at(quad.duv_t, 0)));
            const Vec3 along_v = add(scale(grad_s, core::at(quad.duv_s, 1)), scale(grad_t, core::at(quad.duv_t, 1)));
            one = brdf::hair_direct(lit.albedo, m.roughness, v3(normalise(test.strands_u ? along_u : along_v)), v,
                                    v3(light.toward), colour);
        } else {
            one = brdf::direct(lit, n, v, v3(light.toward), colour);
        }
        for (std::size_t channel = 0; channel < 3; ++channel) {
            core::at(radiance, channel) += core::at(one, channel);
        }
    } else {
        // the bake: the vertex colour doubled, decoded, as the environment's light - (round VCOLOUR) the neutral light
        // where the vertex colour is the material's colour
        const brdf::Rgb bake = lin(test.own_colour ? Vec3{1.0F, 1.0F, 1.0F} : scale(test.bake, kTwo));
        radiance = brdf::ambient(m, nv, bake, bake);
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        out->at(channel) = clamp01(render::rt::display_from_linear(core::at(radiance, channel)));
    }
    return true;
}

// --- drawing ----------------------------------------------------------------------------------------------------------

struct Vertex {
    std::array<float, 3> position;
    std::array<float, 3> normal;
    uint32_t colour;
    std::array<float, 2> uv;
};
struct VertexNoNormal {
    std::array<float, 3> position;
    uint32_t colour;
    std::array<float, 2> uv;
};

uint32_t argb(const Vec3& colour)
{
    const auto byte = [](float value) { return static_cast<uint32_t>(std::lround(clamp01(value) * kByteMax)); };
    constexpr uint32_t kOpaque = 0x80000000U; // (alpha 128: 1 after the shader's doubling)
    return kOpaque | (byte(core::at(colour, 0)) << kRedShift) | (byte(core::at(colour, 1)) << kGreenShift) |
           byte(core::at(colour, 2));
}

// The texture (8 x 8 A8R8G8B8), with the case's kind.
GpuTexture* make_texture(render::Gpu& gpu, const Case& test)
{
    GpuTexture* texture = nullptr;
    if (gpu.create_texture({.width = kTexels, .height = kTexels, .levels = 1, .usage = 0, .format = value::kFormatA8R8G8B8,
                            .pool = value::kPoolManaged},
                           &texture) != value::kResultOk) {
        return nullptr;
    }
    render::GpuLockedRect locked{};
    gpu.lock_texture(texture, 0, &locked, nullptr, 0);
    const std::span<uint8_t> bytes(static_cast<uint8_t*>(locked.bits),
                                   (static_cast<std::size_t>(locked.pitch) * (kTexels - 1)) + (std::size_t{kTexels} * 4));
    for (uint32_t row = 0; row < kTexels; ++row) {
        for (uint32_t column = 0; column < kTexels; ++column) {
            const Vec3 texel = texel_at(column, row);
            const std::size_t at = (static_cast<std::size_t>(row) * static_cast<std::size_t>(locked.pitch)) +
                                   (std::size_t{column} * 4);
            core::at(bytes, at) = static_cast<uint8_t>(std::lround(core::at(texel, 2) * kByteMax));
            core::at(bytes, at + 1) = static_cast<uint8_t>(std::lround(core::at(texel, 1) * kByteMax));
            core::at(bytes, at + 2) = static_cast<uint8_t>(std::lround(core::at(texel, 0) * kByteMax));
            core::at(bytes, at + 3) = kHalfAlpha;
        }
    }
    gpu.unlock_texture(texture, 0);
    if (test.known && render::surface::material_kinds() != nullptr) {
        render::surface::material_kinds()->attach(texture, {.kind = test.kind, .model = test.model, .strands_u = test.strands_u});
    }
    return texture;
}

std::array<float, kMatrixFloats> projection()
{
    const float depth_scale = kFar / (kFar - kNear);
    return {kFov, 0, 0, 0, 0, kFov, 0, 0, 0, 0, depth_scale, 1, 0, 0, -kNear * depth_scale, 0};
}

// (round FIXTURE2) `tint`: a pass tint on pass 0 set after the constants (they reset it) - check_one_light_tint
void draw_case(render::Gpu& gpu, const Case& test, const Quad& quad, GpuTexture* texture, render::GpuPixelShader* shader,
               float tint = 0.0F)
{
    constexpr std::array<float, kMatrixFloats> kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    gpu.clear(0, nullptr, value::kClearTarget, 0, 1.0F, 0);
    gpu.set_render_state(GpuRenderState::kZEnable, 0);
    gpu.set_render_state(GpuRenderState::kZWriteEnable, 0);
    gpu.set_render_state(GpuRenderState::kCullMode, value::kCullNone);
    gpu.set_render_state(GpuRenderState::kAlphaTestEnable, 0);
    gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    gpu.set_render_state(GpuRenderState::kFogEnable, 0);
    gpu.set_render_state(GpuRenderState::kSpecularEnable, 0);
    gpu.set_render_state(GpuRenderState::kLighting, test.lit ? 1 : 0);
    gpu.set_render_state(GpuRenderState::kColourVertex, 1);
    gpu.set_render_state(GpuRenderState::kDiffuseMaterialSource, value::kSourceColour1);
    gpu.set_render_state(GpuRenderState::kAmbientMaterialSource, value::kSourceMaterial);
    gpu.set_render_state(GpuRenderState::kEmissiveMaterialSource, value::kSourceMaterial);
    gpu.set_render_state(GpuRenderState::kAmbient, argb(kAmbient) & kRgbMask);
    gpu.set_render_state(GpuRenderState::kNormalizeNormals, 1);
    gpu.set_transform(render::GpuTransform::kWorld, kIdentity.data());
    gpu.set_transform(render::GpuTransform::kView, kIdentity.data());
    const std::array<float, kMatrixFloats> proj = projection();
    gpu.set_transform(render::GpuTransform::kProjection, proj.data());
    gpu.set_material({.diffuse = {1, 1, 1, 1},
                      .ambient = {core::at(kMaterialAmbient, 0), core::at(kMaterialAmbient, 1), core::at(kMaterialAmbient, 2), 1},
                      .specular = {},
                      .emissive = {},
                      .power = 0});
    render::GpuLight light{};
    const Light& given = light_of(test); // (added for the characters: a case's own light)
    light.type = value::kLightDirectional;
    light.diffuse = {core::at(given.colour, 0), core::at(given.colour, 1), core::at(given.colour, 2), 1};
    light.direction = scale(given.toward, -1.0F);
    gpu.set_light(0, light);
    gpu.enable_light(0, true);
    for (uint32_t index = 1; index < kLights; ++index) {
        gpu.enable_light(index, false);
    }
    gpu.set_texture(0, texture);
    for (const GpuSamplerState state : {GpuSamplerState::kMinFilter, GpuSamplerState::kMagFilter, GpuSamplerState::kMipFilter}) {
        gpu.set_sampler_state(0, state, value::kFilterPoint);
    }
    gpu.set_sampler_state(0, GpuSamplerState::kAddressU, value::kAddressClamp);
    gpu.set_sampler_state(0, GpuSamplerState::kAddressV, value::kAddressClamp);
    gpu.set_stage_state(0, GpuStageState::kTexCoordIndex, test.environment ? value::kTexGenCameraReflection : 0);
    gpu.set_pixel_shader(shader);
    const std::array<float, 4> c0{kMid, kMid, kMid, kMid};
    gpu.set_pixel_constants(0, c0.data(), 1);
    const Vec3 normal = quad_normal(quad);
    const uint32_t colour = argb(test.bake);
    std::array<Vertex, kCornerCount> vertices{};
    std::array<VertexNoNormal, kCornerCount> plain{};
    constexpr std::array<std::array<float, 2>, kCornerCount> kCorners{{{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}}};
    for (std::size_t i = 0; i < kCorners.size(); ++i) {
        const float along_s = core::at(kCorners.at(i), 0);
        const float along_t = core::at(kCorners.at(i), 1);
        const Vec3 point = add(quad.corner, add(scale(quad.edge_s, along_s), scale(quad.edge_t, along_t)));
        const std::array<float, 2> uv{
            core::at(quad.uv0, 0) + (along_s * core::at(quad.duv_s, 0)) + (along_t * core::at(quad.duv_t, 0)),
            core::at(quad.uv0, 1) + (along_s * core::at(quad.duv_s, 1)) + (along_t * core::at(quad.duv_t, 1))};
        vertices.at(i) = {.position = point, .normal = normal, .colour = colour, .uv = uv};
        plain.at(i) = {.position = point, .colour = colour, .uv = uv};
    }
    if (tint > 0.0F) {
        gpu.set_pass_tint({tint, tint, tint}, 1U);
    }
    gpu.set_surface_coat({test.coat, static_cast<float>(test.coat_masks),
                          static_cast<float>(render::rt::kInPlaceLacquer),
                          test.pane ? 1.0F : 0.0F}); // (round SKIN; round U2: the lacquer's)
    gpu.set_own_colour(test.own_colour); // (round VCOLOUR)
    if (test.normals) {
        gpu.set_vertex_format(kFvfPosition | kFvfNormal | kFvfDiffuse | kFvfTex1);
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 2, vertices.data(), sizeof(Vertex));
    } else {
        gpu.set_vertex_format(kFvfPosition | kFvfDiffuse | kFvfTex1);
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 2, plain.data(), sizeof(VertexNoNormal));
    }
    gpu.set_surface_coat({});
    gpu.set_own_colour(false);
    gpu.set_stage_state(0, GpuStageState::kTexCoordIndex, 0);
}

void run_case(render::Gpu& gpu, GpuSurface* target, const Case& test, render::GpuPixelShader* shader, Tally* tally)
{
    vk::RtPbrSettings settings;
    settings.on = test.pbr;
    vk::set_rt_pbr_settings(settings);
    GpuTexture* texture = make_texture(gpu, test);
    const Quad quad = make_quad(test.yaw, test.pitch, test.mapping);
    gpu.begin_scene();
    gpu.set_render_target(0, target);
    gpu.set_depth_surface(nullptr);
    gpu.set_viewport({.x = 0, .y = 0, .width = kSize, .height = kSize, .min_z = 0.0F, .max_z = 1.0F});
    draw_case(gpu, test, quad, texture, shader);
    gpu.set_render_target(0, nullptr);
    gpu.end_scene();
    std::vector<uint8_t> bytes;
    const bool read = vk::read_surface(target, &bytes) && bytes.size() >= static_cast<std::size_t>(kSize) * kSize * kHalfPixelBytes;
    gpu.release_texture(texture);
    if (!read) {
        tally->check(false, test.name + ": read back");
        return;
    }
    std::size_t judged = 0;
    std::size_t within = 0;
    std::size_t finite = 0;
    float worst = 0.0F;
    std::string worst_at;
    for (uint32_t py = 0; py < kSize; ++py) {
        for (uint32_t px = 0; px < kSize; ++px) {
            const std::size_t pixel = (static_cast<std::size_t>(py) * kSize) + px;
            Vec3 got{};
            bool all_finite = true;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const std::size_t at = (pixel * kHalfPixelBytes) + (channel * 2);
                got.at(channel) =
                    from_half(static_cast<uint16_t>(core::at(bytes, at) | (core::at(bytes, at + 1) << kHighByte)));
                all_finite = all_finite && std::isfinite(got.at(channel));
            }
            finite += all_finite ? 1U : 0U;
            Vec3 want{};
            if (!expected(test, quad, px, py, &want)) {
                continue;
            }
            ++judged;
            float difference = 0.0F;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                difference = std::max(difference, std::fabs(got.at(channel) - want.at(channel)));
            }
            if (!all_finite || difference > worst) {
                worst = all_finite ? difference : std::numeric_limits<float>::infinity();
                worst_at = text::format(" (at %u, %u: %.4f %.4f %.4f, expected %.4f %.4f %.4f)", px, py,
                                        static_cast<double>(core::at(got, 0)), static_cast<double>(core::at(got, 1)), static_cast<double>(core::at(got, 2)),
                                        static_cast<double>(core::at(want, 0)), static_cast<double>(core::at(want, 1)), static_cast<double>(core::at(want, 2)));
            }
            within += difference <= kTolerance ? 1U : 0U;
        }
    }
    const double share = judged != 0 ? static_cast<double>(within) / static_cast<double>(judged) : 0.0;
    tally->check(judged > kLeastJudged && share >= kShareWithin && worst <= kWorstTolerance,
                 text::format("%s: %zu pixels against the processor, %.2f%% within %.3f, the worst %.4f%s", test.name.c_str(),
                              judged, share * 100.0, static_cast<double>(kTolerance), static_cast<double>(worst),
                              worst > kTolerance ? worst_at.c_str() : ""));
    tally->check(finite == static_cast<std::size_t>(kSize) * kSize, test.name + ": every pixel finite");
}

// --perf: the cost of a full-screen layer at 1920 x 1080 (a quad filling the target, drawn many times in one scene)
// with rt_pbr off, and on lit and baked with a kind - the wall time per layer once the device has finished (not a check).
void measure_cost(render::Gpu& gpu, render::GpuPixelShader* shader)
{
    constexpr uint32_t kWide = 1920;
    constexpr uint32_t kTall = 1080;
    constexpr int kLayers = 200;
    constexpr float kCover = 3.0F; // (the quad grown to fill the screen)
    constexpr double kMilliseconds = 1000.0;
    GpuSurface* target = nullptr;
    if (gpu.create_render_target({.width = kWide, .height = kTall, .format = value::kFormatA8R8G8B8, .samples = 0, .quality = 0,
                                  .lockable_or_discard = true},
                                 &target) != value::kResultOk) {
        return;
    }
    Quad quad = make_quad(0.0F, 0.0F, Mapping::kPlain);
    quad.edge_s = scale(quad.edge_s, kCover);
    quad.edge_t = scale(quad.edge_t, kCover);
    quad.corner = sub(Vec3{0.0F, 0.0F, kDepth}, scale(add(quad.edge_s, quad.edge_t), kMid));
    struct Mode {
        const char* name;
        bool pbr;
        bool lit;
        MaterialKind kind = MaterialKind::kConcreteSmooth;
        bool model = false;
    };
    for (const Mode mode :
         {Mode{.name = "rt_pbr off", .pbr = false, .lit = true}, Mode{.name = "lit", .pbr = true, .lit = true},
          Mode{.name = "baked", .pbr = true, .lit = false},
          Mode{.name = "lit, a character's skin", .pbr = true, .lit = true, .kind = MaterialKind::kSkin, .model = true},
          Mode{.name = "lit, a character's garment", .pbr = true, .lit = true, .kind = MaterialKind::kCloth, .model = true},
          Mode{.name = "lit, a character's hair", .pbr = true, .lit = true, .kind = MaterialKind::kHair, .model = true}}) {
        vk::set_rt_pbr_settings({.on = mode.pbr});
        const Case test{.name = mode.name, .lit = mode.lit, .kind = mode.kind, .model = mode.model};
        GpuTexture* texture = make_texture(gpu, test);
        double seconds = 0.0;
        for (int pass = 0; pass < 2; ++pass) { // (the first warms the pipelines)
            const auto start = std::chrono::steady_clock::now();
            gpu.begin_scene();
            gpu.set_render_target(0, target);
            gpu.set_depth_surface(nullptr);
            gpu.set_viewport({.x = 0, .y = 0, .width = kWide, .height = kTall, .min_z = 0.0F, .max_z = 1.0F});
            for (int layer = 0; layer < kLayers; ++layer) {
                draw_case(gpu, test, quad, texture, shader);
            }
            gpu.set_render_target(0, nullptr);
            gpu.end_scene();
            std::vector<uint8_t> bytes;
            (void)vk::read_surface(target, &bytes);
            seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }
        text::print("  cost: %s - %.3f ms a full-screen layer (%d layers at %ux%u, with the clear per layer)\n", mode.name,
                    seconds * kMilliseconds / kLayers, kLayers, kWide, kTall);
        gpu.release_texture(texture);
    }
    gpu.release_surface(target);
}

void check_kind_moves(render::Gpu& gpu, GpuSurface* target, render::GpuPixelShader* shader, Tally* tally)
{
    // The same quad as metal and with no kind: the kind must change the picture (a check that it is used).
    const Case with{.name = "kind used", .lit = false, .bake = {kMid, kMid, kMid}, .kind = MaterialKind::kMetal};
    Case without = with;
    without.known = false;
    std::array<std::vector<uint8_t>, 2> pictures;
    for (std::size_t i = 0; i < 2; ++i) {
        vk::set_rt_pbr_settings({.on = true});
        GpuTexture* texture = make_texture(gpu, i == 0 ? with : without);
        gpu.begin_scene();
        gpu.set_render_target(0, target);
        gpu.set_depth_surface(nullptr);
        gpu.set_viewport({.x = 0, .y = 0, .width = kSize, .height = kSize, .min_z = 0.0F, .max_z = 1.0F});
        draw_case(gpu, i == 0 ? with : without, make_quad(0.0F, 0.0F, Mapping::kPlain), texture, shader);
        gpu.set_render_target(0, nullptr);
        gpu.end_scene();
        (void)vk::read_surface(target, &pictures.at(i));
        gpu.release_texture(texture);
    }
    std::size_t differ = 0;
    for (std::size_t i = 0; i < core::at(pictures, 0).size() && i < core::at(pictures, 1).size(); i += 2) {
        differ += core::at(pictures, 0).at(i) != core::at(pictures, 1).at(i) ? 1U : 0U;
    }
    tally->check(differ > kLeastChanged, text::format("the kind changes the baked picture (%zu channels differ)", differ));
}

// --- (round FIXTURE2 - one lighting path for the objects) the one light takes no game colour ---------------------------
// A lit quad drawn four ways: the lights linear (round O's one light - GpuRenderState::kLinearLights, the
// light store's light) with and without a pass tint of 2 (the game's colour on the object - the time of day's model
// colour x the light field's ratio, render_pc/pc_mesh_render.cpp set_pixel_shader_colored); then the game's own lights
// with and without it. The one light's picture is the same either way (the store's light is this renderer's own: no game
// colour on it - Training's white skater, its tint 4.6 x the light); the game's own lights still take it (the tint
// reaches the shading - the check means something).
void check_one_light_tint(render::Gpu& gpu, GpuSurface* target, render::GpuPixelShader* shader, Tally* tally)
{
    const Case lit{.name = "one light", .yaw = 0.61F, .pitch = 0.35F};
    std::array<std::vector<uint8_t>, 4> pictures;
    vk::set_rt_pbr_settings({.on = true});
    for (std::size_t i = 0; i < pictures.size(); ++i) {
        const bool linear = i < 2;
        const bool tinted = (i % 2) == 1;
        GpuTexture* texture = make_texture(gpu, lit);
        gpu.begin_scene();
        gpu.set_render_target(0, target);
        gpu.set_depth_surface(nullptr);
        gpu.set_viewport({.x = 0, .y = 0, .width = kSize, .height = kSize, .min_z = 0.0F, .max_z = 1.0F});
        gpu.set_render_state(GpuRenderState::kLinearLights, linear ? 1U : 0U);
        constexpr float kTint = 2.0F;
        draw_case(gpu, lit, make_quad(lit.yaw, lit.pitch, Mapping::kPlain), texture, shader, tinted ? kTint : 0.0F);
        gpu.set_pass_tint({1.0F, 1.0F, 1.0F}, 0U);
        gpu.set_render_state(GpuRenderState::kLinearLights, 0U);
        gpu.set_render_target(0, nullptr);
        gpu.end_scene();
        (void)vk::read_surface(target, &pictures.at(i));
        gpu.release_texture(texture);
    }
    const auto apart = [&pictures](std::size_t a, std::size_t b, std::size_t* lit_pixels) {
        float most = 0.0F;
        const std::vector<uint8_t>& one = core::at(pictures, a);
        const std::vector<uint8_t>& two = core::at(pictures, b);
        for (std::size_t at = 0; at + 1 < one.size() && at + 1 < two.size(); at += 2) {
            const float x = from_half(static_cast<uint16_t>(core::at(one, at) | (core::at(one, at + 1) << kHighByte)));
            const float y = from_half(static_cast<uint16_t>(core::at(two, at) | (core::at(two, at + 1) << kHighByte)));
            if (std::isfinite(x) && std::isfinite(y)) {
                most = std::max(most, std::fabs(x - y));
                *lit_pixels += x > 0.0F ? 1U : 0U;
            }
        }
        return most;
    };
    std::size_t lit_one = 0;
    std::size_t lit_game = 0;
    const float one_light = apart(0, 1, &lit_one);
    const float game_lights = apart(2, 3, &lit_game);
    tally->check(lit_one > kLeastChanged && one_light <= kTolerance,
                 text::format("the one light: the picture with a pass tint of 2 as without it (%zu lit channels, at most "
                              "%.5f apart)",
                              lit_one, one_light));
    tally->check(lit_game > kLeastChanged && game_lights > 0.05F,
                 text::format("the game's own lights take the tint (%.3f apart at most)", game_lights));
}

int window_position(int display)
{
    int displays = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&displays);
    int chosen = display;
    if (chosen <= 0) {
        chosen = displays > 1 ? 2 : 1;
    }
    int position = static_cast<int>(SDL_WINDOWPOS_CENTERED);
    if (ids != nullptr && chosen <= displays) {
        const std::span<const SDL_DisplayID> listed(ids, static_cast<size_t>(displays));
        position = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(core::at(listed, chosen - 1)));
    }
    SDL_free(ids);
    return position;
}

bool open_device(const Options& options, SDL_Window* window)
{
    vk::set_context_options({.validation = options.validation, .device_index = options.device, .on_message = print_line},
                            window);
    render::GpuContext& context = vk::gpu_context();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return false;
    }
    text::print("validation layer: %s\n", vk::backend().context.validation_on() ? "on" : "off (not installed, or not asked for)");
    context.configure({.width = kWindowSize,
                       .height = kWindowSize,
                       .windowed = true,
                       .vsync = true,
                       .samples = 0,
                       .sample_quality = 0,
                       .colour_format = value::kFormatX8R8G8B8,
                       .depth_format = value::kFormatD24S8});
    const long made = context.create_device(
        {.width = kWindowSize, .height = kWindowSize, .hardware_vertices = true, .samples = 0, .sample_quality = 0});
    if (made != value::kResultOk) {
        text::print("create_device failed (%ld)\n", made);
        context.shutdown();
        return false;
    }
    context.mark_ready();
    text::print("device: %s\n", context.adapter().description.data());
    return true;
}

// (added for the characters) A character model's textures: skin, cloth, denim, hair - lit from the front and from behind -
// against the processor; the same kinds on a world texture lit as any other material.
void check_characters(render::Gpu& gpu, GpuSurface* target, render::GpuPixelShader* shader, Tally* tally)
{
    constexpr float kYaw = 0.61F;
    constexpr float kPitch = 0.35F;
    // (from behind and above the quad, toward the camera's side a little)
    const Light behind{.toward = normalise({0.35F, 0.25F, 0.9F}), .colour = {0.9F, 0.85F, 0.8F}};
    const Vec3 warm{0.8F, 0.7F, 0.65F};
    const std::array<Case, 8> cases{{
        {.name = "characters: skin, lit", .yaw = kYaw, .pitch = kPitch, .bake = warm, .kind = MaterialKind::kSkin, .model = true},
        {.name = "characters: skin, lit from behind, u mirrored", .yaw = -kYaw, .pitch = kPitch, .mapping = Mapping::kMirrored,
         .bake = warm, .light = behind, .kind = MaterialKind::kSkin, .model = true},
        {.name = "characters: cloth's sheen", .yaw = kYaw, .pitch = kPitch, .bake = warm, .kind = MaterialKind::kCloth, .model = true},
        {.name = "characters: denim, lit from behind", .yaw = -kYaw, .pitch = -kPitch, .bake = warm, .light = behind,
         .kind = MaterialKind::kDenim, .model = true},
        {.name = "characters: hair, strands along v", .yaw = kYaw, .pitch = kPitch, .bake = warm, .kind = MaterialKind::kHair, .model = true},
        {.name = "characters: hair, strands along u, mapping turned", .yaw = -kYaw, .pitch = kPitch, .mapping = Mapping::kRotated,
         .bake = warm, .kind = MaterialKind::kHair, .model = true, .strands_u = true},
        {.name = "a world texture that shows cloth: no sheen", .yaw = kYaw, .pitch = kPitch, .bake = warm, .kind = MaterialKind::kCloth},
        {.name = "a world texture that shows hair: no fibres", .yaw = kYaw, .pitch = kPitch, .bake = warm, .kind = MaterialKind::kHair},
    }};
    for (const Case& test : cases) {
        run_case(gpu, target, test, shader, tally);
    }
}

int run(const Options& options, SDL_Window* window)
{
    if (!open_device(options, window)) {
        return vk::loader_version() == 0 ? 2 : 1;
    }
    Tally tally;
    render::Gpu& gpu = vk::gpu();
    render::GpuPixelShader* shader = nullptr;
    GpuSurface* target = nullptr;
    const bool made = gpu.create_pixel_shader(kShader.data(), static_cast<uint32_t>(kShader.size()), &shader) == value::kResultOk &&
                      gpu.create_render_target({.width = kSize,
                                                .height = kSize,
                                                .format = value::kFormatA16B16G16R16F,
                                                .samples = 0,
                                                .quality = 0,
                                                .lockable_or_discard = true},
                                               &target) == value::kResultOk;
    tally.check(made, "the material shader and a 16-bit float target made");
    if (made) {
        render::rt::set_sun_override(&kSunToward);
        constexpr float kYaw = 0.61F;   // 35 degrees
        constexpr float kPitch = 0.35F; // 20 degrees
        const Vec3 dark{0.12F, 0.11F, 0.1F};
        // (round SKIN) a shine mask's coat: its mask passes - stage 0 where its texel's alpha is (opaque, the texel's
        // alone), where it is clear (2 x the vertex alpha x it), and both at a strength of 0.6
        constexpr uint32_t kCoatWhereOpaque = render::rt::kMaskOpaque | render::rt::kCoatMaskTexelAlpha;
        constexpr uint32_t kCoatWhereClear = render::rt::kMaskClear;
        constexpr uint32_t kCoatClearTexel = render::rt::kMaskClear | render::rt::kCoatMaskTexelAlpha;
        const Vec3 yellow{0.5F, 0.5F, 0.0F}; // (round VCOLOUR: the C-O-M-B-O letters' vertex colour, 128 128 0)
        const Vec3 black_paint{0.03F, 0.03F, 0.03F}; // (round VCOLOUR2: the PT Cruiser body's one vertex colour, 08 08 08)
        const std::array<Case, 26> cases{{
            {.name = "lit, facing the camera"},
            {.name = "lit, turned 35 / 20 degrees", .yaw = kYaw, .pitch = kPitch},
            {.name = "lit, u mirrored", .yaw = kYaw, .pitch = kPitch, .mapping = Mapping::kMirrored},
            {.name = "lit, mapping turned 90 degrees", .yaw = -kYaw, .pitch = kPitch, .mapping = Mapping::kRotated},
            {.name = "lit, u and v mirrored", .yaw = kYaw, .pitch = -kPitch, .mapping = Mapping::kBoth},
            {.name = "baked, sunlit", .yaw = kYaw, .pitch = kPitch, .lit = false},
            {.name = "baked, in the shade",
             .yaw = -kYaw,
             .pitch = kPitch,
             .mapping = Mapping::kMirrored,
             .lit = false,
             .bake = dark},
            {.name = "baked, no normals in the vertices",
             .yaw = kYaw,
             .pitch = -kPitch,
             .lit = false,
             .normals = false},
            {.name = "lit, metal", .yaw = kYaw, .pitch = kPitch, .kind = MaterialKind::kMetal},
            {.name = "baked, metal", .yaw = -kYaw, .pitch = kPitch, .lit = false, .kind = MaterialKind::kMetal},
            {.name = "lit, glass (roughness 0)", .yaw = kYaw, .pitch = kPitch, .kind = MaterialKind::kGlass},
            {.name = "lit, texture coordinates constant", .yaw = kYaw, .mapping = Mapping::kConstant},
            {.name = "lit, no kind: painted", .yaw = kYaw, .pitch = kPitch, .known = false},
            {.name = "rt_pbr off, lit: the original's", .yaw = kYaw, .pitch = kPitch, .pbr = false},
            {.name = "rt_pbr off, baked: the original's", .yaw = kYaw, .lit = false, .pbr = false},
            {.name = "lit, a shine mask's coat where the texel is opaque",
             .yaw = kYaw,
             .pitch = kPitch,
             .coat = 1.0F,
             .coat_masks = kCoatWhereOpaque},
            {.name = "baked, a coat where the texture is clear (vertex alpha)",
             .yaw = kYaw,
             .pitch = kPitch,
             .lit = false,
             .coat = 1.0F,
             .coat_masks = kCoatWhereClear},
            {.name = "lit, a coat at 0.6 under two masks",
             .yaw = -kYaw,
             .pitch = kPitch,
             .coat = 0.6F,
             .coat_masks = kCoatWhereOpaque | (kCoatClearTexel << render::rt::kCoatMaskBits)},
            // (round VCOLOUR) an object whose vertex colour is its material's colour: lit, baked with normals and without
            {.name = "own colour, lit: the vertex colour in the albedo",
             .yaw = kYaw,
             .pitch = kPitch,
             .bake = yellow,
             .own_colour = true},
            {.name = "own colour, baked: the vertex colour in the albedo, not the light",
             .yaw = kYaw,
             .pitch = kPitch,
             .lit = false,
             .bake = yellow,
             .own_colour = true},
            {.name = "own colour, baked, no normals (the letters' vertex format)",
             .yaw = -kYaw,
             .pitch = kPitch,
             .lit = false,
             .normals = false,
             .bake = yellow,
             .own_colour = true},
            // (round VCOLOUR2) one vertex colour over a grey texture: the PT Cruiser's black body
            {.name = "own colour, lit: one dark vertex colour over the texture",
             .yaw = kYaw,
             .pitch = kPitch,
             .bake = black_paint,
             .own_colour = true},
            // a painted reflection (an environment map): its picture's mean colour at every pixel, whatever the view; a coat
            // on a bare metal: the share it covers has the texture's colour again
            {.name = "an environment map, lit: its mean colour", .yaw = kYaw, .pitch = kPitch, .environment = true},
            {.name = "an environment map, baked: its mean colour",
             .yaw = -kYaw,
             .pitch = kPitch,
             .lit = false,
             .environment = true},
            {.name = "an environment map on a pane, lit: no colour of its own",
             .yaw = kYaw,
             .pitch = kPitch,
             .environment = true,
             .pane = true},
            {.name = "lit, metal under a coat where the texel is opaque",
             .yaw = kYaw,
             .pitch = kPitch,
             .kind = MaterialKind::kMetal,
             .coat = 1.0F,
             .coat_masks = kCoatWhereOpaque},
        }};
        for (const Case& test : cases) {
            run_case(gpu, target, test, shader, &tally);
        }
        check_characters(gpu, target, shader, &tally); // (added for the characters)
        check_kind_moves(gpu, target, shader, &tally);
        check_one_light_tint(gpu, target, shader, &tally); // (round FIXTURE2)
        if (options.perf) {
            measure_cost(gpu, shader);
        }
        render::rt::set_sun_override(nullptr);
        tally.check(vk::material_kinds_attached() > 0, "kinds attached through engine/gfx/material_kinds.h");
    }
    if (target != nullptr) {
        gpu.release_surface(target);
    }
    if (shader != nullptr) {
        gpu.release_pixel_shader(shader);
    }
    vk::set_rt_pbr_settings({});
    vk::gpu_context().shutdown();
    tally.check(validation_messages() == 0, text::format("validation messages: %d", validation_messages()));
    text::print("%d checks passed, %d failed\n", tally.passed, tally.failed);
    return tally.failed == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const Options options = read_options(std::span(argv, static_cast<size_t>(argc)));
    text::print("thug2_vulkan_pbr_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
    if (!vk::open_loader()) {
        text::print("no Vulkan loader (vulkan-1.dll) for this process\n");
        return 2;
    }
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        text::print("SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const int position = window_position(options.display);
    SDL_Window* window =
        SDL_CreateWindow("thug2 Vulkan per-pixel lighting check", kWindowSize, kWindowSize, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
    if (window == nullptr) {
        text::print("SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_Quit();
        return 2;
    }
    SDL_SetWindowPosition(window, position, position);
    tests::show_behind(window);
    int result = 1;
    try {
        result = run(options, window);
    } catch (const std::exception& error) {
        text::print("the check stopped: %s\n", error.what());
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
