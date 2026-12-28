// NOT ORIGINAL - thug2_vulkan_restir_check.exe: the lamps' direct light by ReSTIR DI (gpu_vulkan/vulkan_restir_di.h; path
// tracing plan, stage 4) tried on this machine against the reference path tracer's direct light (vulkan_path_reference.h,
// one bounce, the emitting surfaces and the lamps alone - `pt ref ... only emit,lamps`) and against answers worked out on
// the processor. Everything goes through the installed render::rt::RayTracing as the game's frame record feeds it: a
// large floor, a disc of 16 emitting triangles above it facing down (a light store: radiance Le), a wall casting shadows,
// and analytic lamps of very different power (rt_lights.h's lamp model).
//   - still scene: the mean over many frames (reservoirs reused in time and space) of the floor's and the wall's pixels
//     within 2 % of the reference's; the emitting triangles found by the shared scan (vulkan_light_list.h);
//   - disocclusion: the camera swapped between two views every frame (the wall hides other floor from each - history
//     taken back through the other camera, failing its tests where the surface differs): the mean in the first view still
//     within 2 % of the reference's;
//   - a moving light: the brightest of 32 lamps circling, the reservoirs kept from frame to frame: the mean over the frames
//     within 2 % of the exact light the processor works out for each frame (the lamp model and the light model);
//   - many lights of very different power: the per-frame error against the converged answer with the reuse and without it
//     (one light from the list a pixel, no reuse - the light list alone): much lower;
//   - (round PT4b) a lamp drawn in a texture (the disc's emission on 1 in 64 texels): every emitting triangle listed,
//     though the scan's points miss the lamp texels of some (none lost); the mean within 2 % of the reference's; the
//     per-frame error low (the target the sample's own emission - not its triangle's mean);
//   - (round PT4c) a still floor lit by 4 dim lamps near among 120 bright far away: each pixel's variation over the
//     frames (the lamps' light alone, what the game's inputs carry) at least 2 x lower with the light grid than with the
//     list by power - the candidates alone and with the temporal reuse; with the spatial reuse lower than the list by
//     power's; both means within 2 % of the exact light;
//   - (round PT4d) the same as a temporal denoiser gets it (a running average over the frames): with permutation
//     sampling and the boiling filter (vulkan_light_list.h restir_denoiser_glsl) the error's frame-to-frame correlation
//     and what the running average still varies by lower than without; the mean within 2 % of the exact light;
//   - (round U0 COLOUR) the grey card: the still scene's white lamps and disc on grey surfaces - the direct light's channels
//     within 1 % of each other (ReSTIR's and the reference's);
//   - (round PHOTOMETRY) the absolute scale: a light file's lamp in lumens (the disc) over the floor - the floor's
//     illuminance in lux (the lamps' light x rt_sky.h unit_illuminance) within 3 % of Lambert's polygon formula;
//   - (round LD5) a far lamp seen through a hole in a roof, 48 bright lamps hidden over it: the lit floor's mean guided by
//     the light grid's visible lights and unguided both within 2 % of the exact light (the guide unbiased), each pixel's
//     variation over the frames at least 2 x lower guided;
//   - (round FLICK1) a surface 20, 5 and 1 units beside a long fitting, and under a shade: the lamps' light within 3 % of
//     Lambert's polygon formula in bands by the distance from it, the candidates alone and as shipped (a light ray that
//     ran parallel to its sample's direction ended beyond a near lamp's own plane: 1 - 37 % of the light at 5 units);
//   - no estimate NaN or infinite; the validation layer silent; the passes' device time printed.
//   thug2_vulkan_restir_check [--device N] [--display N] [--no-validation] [--case near]
// Exit code: 0 when every check passed, 1 when one failed, 2 when this machine has no Vulkan ray queries for this process.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/parse_number.h"
#include "base/maths/view_transforms.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_emission_map.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_surface_class.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "gpu_vulkan/vulkan_path_reference.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "platform/run_log.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

namespace value = render::gpu_value;
namespace rt = render::rt;
namespace path = render::rt::path;
namespace brdf = render::rt::brdf;
namespace vk = render::vulkan;
using Vec3 = std::array<double, 3>;
using Rgb = std::array<double, 3>;

constexpr int kWindowWidth = 160;
constexpr int kWindowHeight = 120;
constexpr uint32_t kWidth = 160;
constexpr uint32_t kHeight = 120;
constexpr int kBitsPerByte = 8;
constexpr uint32_t kFvf = 0x142; // XYZ | DIFFUSE | TEX1
constexpr uint32_t kStride = 24; // the position, the colour at 12, the uv at 16
constexpr uint32_t kColourAt = 12;
constexpr uint32_t kUvAt = 16;
constexpr uint32_t kGrey = 0x80808080U;
constexpr float kNearZ = 2.0F;
constexpr float kFarZ = 20000.0F;
constexpr double kHalfFovTan = 0.57735026918962576; // tan 30 degrees
constexpr float kFloorHalf = 6000.0F;
constexpr double kDiscHeight = 300.0;
constexpr double kDiscRadius = 120.0;
constexpr int kDiscSides = 16;
constexpr float kDiscRadiance = 4.0F;
constexpr double kWallZ = 260.0;
constexpr double kWallHalf = 400.0;
constexpr double kWallHeight = 160.0;
constexpr uint32_t kWorldOpaque = rt::kWorld | rt::kOpaque | rt::kCastsShadow;
constexpr double kAgreement = 0.02;
constexpr uint32_t kLayerBlend = 5;          // (round ALBEDO's layer case) an alpha blend
constexpr float kLayerAlphaRef = 0.5F;       // ... alpha tested
constexpr double kLayerShareLeast = 0.95;    // ... the light under it at least this share of the light without it // (the brief: the realtime mean within 2 % of the reference's)
constexpr float kRoughness = 0.6F;
constexpr float kF0 = 0.04F;
constexpr float kAlbedo = 0.7F;
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kFirstRow = 40; // the region compared: these rows down to the bottom, every column
// (light_store.h the flags' blue: the emission on the lamp texels alone - round FG: the bake's test coded, rt_lights.h
// lamp_texel_code; the white texels on black pass any floor up to their luminance, the texture's median is black)
const uint32_t kCelLampTexels = rt::lamp_texel_code(0.0F, false);
// (round PT4b) the lamp texture: kLampTextureSide^2 texels, white on every kLampTexelEvery-th row and column, black
// elsewhere - 1 in 64 texels lit, each triangle of the disc holding a few of them or none at the scan's points
constexpr uint32_t kLampTextureSide = 32;
constexpr uint32_t kLampTexelEvery = 8;
// (its per-frame relative RMS error at most: 0.86 measured - the reference's own pixels part of it; with the triangle's
// mean radiance as the target, before round PT4b, 5.5)
constexpr double kTexturedLampRms = 1.5;

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
    std::string only; // (--case <name>: that case alone)
};

Options read_options(std::span<char*> arguments)
{
    Options options;
    for (size_t i = 1; i < arguments.size(); ++i) {
        const std::string_view argument = core::at(arguments, i);
        const bool has_value = i + 1 < arguments.size();
        if (argument == "--no-validation") {
            options.validation = false;
        } else if (argument == "--device" && has_value) {
            options.device = text::to_int(core::at(arguments, ++i));
        } else if (argument == "--case" && has_value) {
            options.only = core::at(arguments, ++i);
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

void print_log_line(const char* line) { text::print("  log: %s\n", line); }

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

double x_of(const Vec3& v) { return core::at(v, 0); }
double y_of(const Vec3& v) { return core::at(v, 1); }
double z_of(const Vec3& v) { return core::at(v, 2); }
Vec3 add(const Vec3& a, const Vec3& b) { return {x_of(a) + x_of(b), y_of(a) + y_of(b), z_of(a) + z_of(b)}; }
Vec3 sub(const Vec3& a, const Vec3& b) { return {x_of(a) - x_of(b), y_of(a) - y_of(b), z_of(a) - z_of(b)}; }
Vec3 mul(const Vec3& a, double s) { return {x_of(a) * s, y_of(a) * s, z_of(a) * s}; }
double dot(const Vec3& a, const Vec3& b) { return (x_of(a) * x_of(b)) + (y_of(a) * y_of(b)) + (z_of(a) * z_of(b)); }
Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {(y_of(a) * z_of(b)) - (z_of(a) * y_of(b)), (z_of(a) * x_of(b)) - (x_of(a) * z_of(b)),
            (x_of(a) * y_of(b)) - (y_of(a) * x_of(b))};
}
Vec3 unit(const Vec3& v) { return mul(v, 1.0 / std::sqrt(dot(v, v))); }
double luma(const Rgb& c) { return (0.2126 * core::at(c, 0)) + (0.7152 * core::at(c, 1)) + (0.0722 * core::at(c, 2)); }

// --- the scene ----------------------------------------------------------------------------------------------------------

struct Triangle {
    std::array<Vec3, 3> corners{};
};

std::vector<Triangle> floor_triangles()
{
    const double h = kFloorHalf;
    return {{.corners = {{{-h, 0.0, -h}, {h, 0.0, -h}, {h, 0.0, h}}}}, {.corners = {{{-h, 0.0, -h}, {h, 0.0, h}, {-h, 0.0, h}}}}};
}

std::vector<Triangle> disc_triangles()
{
    std::vector<Triangle> out;
    for (int i = 0; i < kDiscSides; ++i) {
        const double a0 = 2.0 * kPi * i / kDiscSides;
        const double a1 = 2.0 * kPi * (i + 1) / kDiscSides;
        out.push_back({.corners = {{{0.0, kDiscHeight, 0.0},
                                    {kDiscRadius * std::cos(a1), kDiscHeight, kDiscRadius * std::sin(a1)},
                                    {kDiscRadius * std::cos(a0), kDiscHeight, kDiscRadius * std::sin(a0)}}}});
    }
    return out;
}

std::vector<Triangle> wall_triangles()
{
    const double w = kWallHalf;
    const double h = kWallHeight;
    const double z = kWallZ;
    return {{.corners = {{{-w, 0.0, z}, {w, 0.0, z}, {w, h, z}}}}, {.corners = {{{-w, 0.0, z}, {w, h, z}, {-w, h, z}}}}};
}

// (round ALBEDO - NOBIAS3's layer rule in ray_blocked) a square of paint kLayerLift units over the floor round the
// disc's foot - New Orleans' road lines: a mesh a little over the asphalt, blended and alpha-tested (a cut-out that casts).
// Its texture a fine checker of cut texels (kLayerUvPerUnit: a texel 1 / (2 x it) units): the camera's rays reach the
// floor through its holes while the light rays from there, slanting up toward the disc, meet its solid texels - which
// block them unless the layer rule lets the floor's own layer pass (without the rule: the floor in the holes about half
// as lit).
constexpr double kLayerHalf = 200.0;
constexpr double kLayerLift = 2.0;       // (under ff_key.h kLayerLift, RAY_LAYER_LIFT: 4)
constexpr double kLayerUvPerUnit = 2.0;  // (texels 0.25 units: a light ray's run across the lift is several)
std::vector<Triangle> layer_triangles()
{
    const double h = kLayerHalf;
    const double y = kLayerLift;
    return {{.corners = {{{-h, y, -h}, {h, y, -h}, {h, y, h}}}}, {.corners = {{{-h, y, -h}, {h, y, h}, {-h, y, h}}}}};
}

// (round LD5) A roof over the floor at kRoofY (over the camera) with a square hole of kHoleHalf round the y axis: a far lamp
// high over the hole lights the floor under it through the hole alone (Barcelona's cistern: the far lamps seen through its
// one opening), the lamps just over the roof light none of the floor seen.
constexpr double kRoofY = 600.0;
constexpr double kHoleHalf = 60.0;
std::vector<Triangle> roof_triangles()
{
    const double h = kFloorHalf;
    const double g = kHoleHalf;
    const double y = kRoofY;
    const auto rect = [y](double x0, double z0, double x1, double z1) {
        return std::array<Triangle, 2>{Triangle{.corners = {{{x0, y, z0}, {x1, y, z0}, {x1, y, z1}}}},
                                       Triangle{.corners = {{{x0, y, z0}, {x1, y, z1}, {x0, y, z1}}}}};
    };
    std::vector<Triangle> out;
    for (const std::array<Triangle, 2>& two : {rect(-h, g, h, h), rect(-h, -h, h, -g), rect(g, -g, h, g), rect(-h, -g, -g, g)}) {
        out.insert(out.end(), two.begin(), two.end());
    }
    return out;
}

struct SceneMesh {
    rt::MeshId id = 0;
    rt::MaterialId material = 0;
    uint32_t flags = kWorldOpaque; // (round ALBEDO's layer case: the instance's flags)
    render::GpuVertexBuffer* vertices = nullptr;
    render::GpuVertexBuffer* stream = nullptr;
    render::GpuTexture* emission = nullptr; // (round SUBPIX: its emission map - an untextured surface's, white)
};

void put_float(std::span<uint8_t> bytes, std::size_t at, float value)
{
    std::memcpy(bytes.subspan(at, sizeof(value)).data(), &value, sizeof(value));
}
void put_word(std::span<uint8_t> bytes, std::size_t at, uint32_t value)
{
    std::memcpy(bytes.subspan(at, sizeof(value)).data(), &value, sizeof(value));
}

// A mesh of `triangles` (white; untextured, or `lamp_texture`'s texels at uv = x, z over the disc's square) registered;
// `emitting`: with a light store whose every vertex emits kDiscRadiance and has no tint - with `lamp_texture`, a lamp
// drawn in a texture (the store's flag: the emission shown on its lamp texels alone - light_store.h the flags' blue).
bool make_mesh(render::Gpu& gpu, const std::vector<Triangle>& triangles, bool emitting, SceneMesh* mesh,
               render::GpuTexture* lamp_texture = nullptr, double uv_per_unit = 0.0,
               const std::array<float, 3>& radiance = {kDiscRadiance, kDiscRadiance, kDiscRadiance})
{
    const std::size_t vertices = triangles.size() * 3;
    std::vector<uint8_t> bytes(vertices * kStride);
    for (std::size_t t = 0; t < triangles.size(); ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::size_t base = ((t * 3) + k) * kStride;
            const Vec3& corner = core::at(core::at(triangles, t).corners, k);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                put_float(bytes, base + (axis * sizeof(float)), static_cast<float>(core::at(corner, axis)));
            }
            put_word(bytes, base + kColourAt, kGrey);
            // (uv_per_unit: the round ALBEDO layer case's tiling - else the disc's square)
            const double u = uv_per_unit > 0.0 ? x_of(corner) * uv_per_unit : 0.5 + (x_of(corner) / (2.0 * kDiscRadius));
            const double v = uv_per_unit > 0.0 ? z_of(corner) * uv_per_unit : 0.5 + (z_of(corner) / (2.0 * kDiscRadius));
            put_float(bytes, base + kUvAt, static_cast<float>(u));
            put_float(bytes, base + kUvAt + sizeof(float), static_cast<float>(v));
        }
    }
    void* data = nullptr;
    if (gpu.create_vertex_buffer(static_cast<uint32_t>(bytes.size()), 0, kFvf, value::kPoolDefault, &mesh->vertices) !=
            value::kResultOk ||
        gpu.lock_vertex_buffer(mesh->vertices, 0, 0, &data, 0) != value::kResultOk) {
        return false;
    }
    std::memcpy(data, bytes.data(), bytes.size());
    if (gpu.unlock_vertex_buffer(mesh->vertices) != value::kResultOk) {
        return false;
    }
    const rt::Geometry geometry{.vertices = mesh->vertices,
                                .vertex_offset = 0,
                                .vertex_stride = kStride,
                                .vertex_count = static_cast<uint32_t>(vertices),
                                .position_offset = 0,
                                .indices = nullptr,
                                .index_offset = 0,
                                .index_count = 0,
                                .indices_32bit = false,
                                .strip = false,
                                .dynamic = false,
                                .uv_offset = kUvAt,
                                .uv_format = rt::kUvFloat2,
                                .colour_offset = kColourAt,
                                .colour_format = rt::kColourA8R8G8B8};
    mesh->id = rt::next_mesh_id();
    rt::ray_tracing()->add_mesh(mesh->id, geometry);
    mesh->material = rt::next_material_id();
    rt::Material surface;
    surface.colour = {1.0F, 1.0F, 1.0F, 1.0F};
    // (round EMIT) an emitting mesh two-sided - its light from both faces, as every emitter sent before the round (the
    // scene is wound without the game's convention: the disc's front faces up; vulkan_path_check has the one-sided cases)
    surface.flags = rt::kOpaque | (emitting ? rt::kTwoSided : 0U);
    surface.texture = lamp_texture;
    surface.filter = value::kFilterPoint;
    rt::ray_tracing()->set_material(mesh->material, surface);
    if (emitting) {
        rt::StoreWords words = rt::kStoreNone;
        // (a vertex with the store: no tint, its emission; a lamp drawn in a texture: blue 255)
        // (round LD3: its light's faces in the store - both, as the two-sided disc's light was before the round)
        core::at(words, rt::kStoreFlagsWord) = rt::kStoreHas | (rt::kStoreFacesBoth << rt::kStoreFacesShift) |
                                                (lamp_texture != nullptr ? kCelLampTexels : 0U);
        core::at(words, rt::kStoreEmitWord) = rt::store_light(radiance);
        const std::vector<rt::StoreWords> stream(vertices, words);
        const auto stream_bytes = static_cast<uint32_t>(stream.size() * rt::kStoreBytes);
        if (gpu.create_vertex_buffer(stream_bytes, 0, 0, value::kPoolDefault, &mesh->stream) != value::kResultOk ||
            gpu.lock_vertex_buffer(mesh->stream, 0, 0, &data, 0) != value::kResultOk) {
            return false;
        }
        std::memcpy(data, stream.data(), stream_bytes);
        if (gpu.unlock_vertex_buffer(mesh->stream) != value::kResultOk) {
            return false;
        }
        rt::ray_tracing()->set_light_stream(mesh->id, mesh->stream);
        // (round SUBPIX) its store's emission read through its emission map (rt_emission_map.h - white: untextured)
        mesh->emission = rt::emission_map_texture(gpu, rt::emission_map({}, 0));
        if (mesh->emission == nullptr) {
            return false;
        }
        rt::ray_tracing()->set_emission_map(mesh->id, mesh->emission);
    }
    return true;
}

// (round PT4b) The lamp texture (kLampTextureSide^2 A8R8G8B8, a white texel every kLampTexelEvery rows and columns).
render::GpuTexture* make_lamp_texture(render::Gpu& gpu)
{
    render::GpuTexture* texture = nullptr;
    if (gpu.create_texture({.width = kLampTextureSide,
                            .height = kLampTextureSide,
                            .levels = 1,
                            .usage = 0,
                            .format = value::kFormatA8R8G8B8,
                            .pool = value::kPoolManaged},
                           &texture) != value::kResultOk) {
        return nullptr;
    }
    render::GpuLockedRect locked;
    if (gpu.lock_texture(texture, 0, &locked, nullptr, 0) != value::kResultOk) {
        gpu.release_texture(texture);
        return nullptr;
    }
    const std::span<uint8_t> into(static_cast<uint8_t*>(locked.bits),
                                  (static_cast<std::size_t>(kLampTextureSide - 1) * static_cast<uint32_t>(locked.pitch)) +
                                      (kLampTextureSide * 4U));
    for (uint32_t row = 0; row < kLampTextureSide; ++row) {
        for (uint32_t column = 0; column < kLampTextureSide; ++column) {
            const bool lit = row % kLampTexelEvery == kLampTexelEvery / 2 && column % kLampTexelEvery == kLampTexelEvery / 2;
            const uint32_t texel = lit ? 0xFFFFFFFFU : 0xFF000000U;
            put_word(into, (static_cast<std::size_t>(row) * static_cast<uint32_t>(locked.pitch)) + (column * 4U), texel);
        }
    }
    gpu.unlock_texture(texture, 0);
    return texture;
}

// (round ALBEDO's layer case) The paint's texture: 2 x 2 texels, white, two of them cut out (alpha 0) - a checker.
render::GpuTexture* make_checker_texture(render::Gpu& gpu)
{
    render::GpuTexture* texture = nullptr;
    if (gpu.create_texture({.width = 2, .height = 2, .levels = 1, .usage = 0, .format = value::kFormatA8R8G8B8,
                            .pool = value::kPoolManaged},
                           &texture) != value::kResultOk) {
        return nullptr;
    }
    render::GpuLockedRect locked;
    if (gpu.lock_texture(texture, 0, &locked, nullptr, 0) != value::kResultOk) {
        gpu.release_texture(texture);
        return nullptr;
    }
    const std::span<uint8_t> into(static_cast<uint8_t*>(locked.bits), static_cast<std::size_t>(locked.pitch) + 8U);
    for (uint32_t row = 0; row < 2; ++row) {
        for (uint32_t column = 0; column < 2; ++column) {
            put_word(into, (static_cast<std::size_t>(row) * static_cast<uint32_t>(locked.pitch)) + (column * 4U),
                     (row + column) % 2 == 0 ? 0xFFFFFFFFU : 0x00FFFFFFU);
        }
    }
    gpu.unlock_texture(texture, 0);
    return texture;
}

void release_mesh(render::Gpu& gpu, SceneMesh* mesh)
{
    if (rt::ray_tracing() != nullptr) {
        if (mesh->stream != nullptr) {
            rt::ray_tracing()->set_light_stream(mesh->id, nullptr);
            rt::ray_tracing()->set_emission_map(mesh->id, nullptr);
        }
        if (mesh->id != 0) {
            rt::ray_tracing()->remove_mesh(mesh->id);
        }
        if (mesh->material != 0) {
            rt::ray_tracing()->remove_material(mesh->material);
        }
    }
    if (mesh->emission != nullptr) {
        gpu.release_texture(mesh->emission);
        mesh->emission = nullptr;
    }
    for (render::GpuVertexBuffer* buffer : {mesh->vertices, mesh->stream}) {
        if (buffer != nullptr) {
            gpu.release_vertex_buffer(buffer);
        }
    }
    *mesh = SceneMesh{};
}

// --- the camera -----------------------------------------------------------------------------------------------------------

constexpr std::size_t kMatrixFloats = 16;
using Matrix = std::array<float, kMatrixFloats>;
const Vec3 kAt{0.0, 0.0, 0.0};
const Vec3 kUp{0.0, 1.0, 0.0};
const Vec3 kEyeA{700.0, 450.0, 0.0};
const Vec3 kEyeB{-250.0, 350.0, 700.0};

rt::ViewDrawn view_from(const Vec3& eye)
{
    Matrix view{};
    Matrix projection{};
    const std::array<float, 3> e{static_cast<float>(x_of(eye)), static_cast<float>(y_of(eye)),
                                 static_cast<float>(z_of(eye))};
    const std::array<float, 3> at{0.0F, 0.0F, 0.0F};
    const std::array<float, 3> up{0.0F, 1.0F, 0.0F};
    maths::matrix_look_at_rh(view, e, at, up);
    const double width = 2.0 * kNearZ * kHalfFovTan;
    const double height = width * static_cast<double>(kHeight) / static_cast<double>(kWidth);
    maths::matrix_perspective_rh(projection, static_cast<float>(width), static_cast<float>(height), kNearZ, kFarZ);
    rt::ViewDrawn drawn;
    constexpr std::size_t kSide = 4;
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            core::at(core::at(drawn.camera.view, row), column) = core::at(view, (row * kSide) + column);
            core::at(core::at(drawn.camera.projection, row), column) = core::at(projection, (row * kSide) + column);
        }
    }
    drawn.camera.position = e;
    drawn.rect = {0, 0, kWidth, kHeight};
    drawn.output_rect = drawn.rect;
    drawn.depth_range = {0.0F, 1.0F};
    return drawn;
}

// The ray through (x, y) of the view from `eye` toward kAt (a pinhole, y down).
Vec3 pixel_ray(const Vec3& eye, double x, double y)
{
    const Vec3 forward = unit(sub(kAt, eye));
    const Vec3 right = unit(cross(forward, kUp));
    const Vec3 up = cross(right, forward);
    const double tx = kHalfFovTan;
    const double ty = tx * static_cast<double>(kHeight) / static_cast<double>(kWidth);
    // (round PIX) pixel p's centre - p + 0.5 here - is the film's coordinate p, as the game's pictures are: the Gpu
    // moves every draw half a pixel (Direct3D 9's pixel centres), and the rays' passes follow the drawn pixel
    // (vulkan_view_matrix.h pixel_to_world)
    const double u = (((x - 0.5) / kWidth) * 2.0) - 1.0;
    const double v = 1.0 - (((y - 0.5) / kHeight) * 2.0);
    return unit(add(add(forward, mul(right, u * tx)), mul(up, v * ty)));
}

// Whether a pixel's ray meets the emitting disc first (its own emission is the reference's at the camera - not a light
// the surfaces get: left out of the comparison).
bool sees_disc(const Vec3& eye, uint32_t x, uint32_t y)
{
    const Vec3 d = pixel_ray(eye, x + 0.5, y + 0.5);
    if (std::abs(y_of(d)) < 1e-9) {
        return false;
    }
    const double t = (kDiscHeight - y_of(eye)) / y_of(d);
    if (t <= 0.0) {
        return false;
    }
    const Vec3 p = add(eye, mul(d, t));
    return (x_of(p) * x_of(p)) + (z_of(p) * z_of(p)) <= (kDiscRadius + 2.0) * (kDiscRadius + 2.0);
}

// --- the device's runs --------------------------------------------------------------------------------------------------

struct Targets {
    render::GpuSurface* colour = nullptr;
    render::GpuSurface* depth = nullptr;
};

bool make_targets(render::Gpu& gpu, Targets* out)
{
    const render::GpuSurfaceDesc colour{.width = kWidth,
                                        .height = kHeight,
                                        .format = value::kFormatA16B16G16R16F,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = false};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    return gpu.create_render_target(colour, &out->colour) == value::kResultOk &&
           gpu.create_depth_surface(depth, &out->depth) == value::kResultOk;
}

void release_targets(render::Gpu& gpu, const Targets& targets)
{
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (render::GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
}

uint64_t& frame_number()
{
    static uint64_t frame = 0;
    return frame;
}

void draw_frame(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes, const rt::ViewDrawn& view)
{
    rt::FrameRecord& record = rt::frame_record();
    record = rt::FrameRecord{};
    record.frame = ++frame_number();
    constexpr std::array<std::array<float, 4>, 3> kIdentityRows{
        {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}};
    for (const SceneMesh& mesh : meshes) {
        record.instances.push_back(
            {.mesh = mesh.id, .material = mesh.material, .flags = mesh.flags, .object_to_world = kIdentityRows});
    }
    gpu.begin_scene();
    rt::ray_tracing()->begin_frame(record);
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    gpu.set_viewport({.x = 0, .y = 0, .width = kWidth, .height = kHeight, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth, 0, 1.0F, 0);
    rt::opaque_view_drawn(view); // (ReSTIR's pass: with the lights, before the shading)
    rt::world_view_drawn(view);  // (the reference's: after the lens)
    gpu.end_scene();
    gpu.present();
}

// The pixels compared from `eye`: the rows from kFirstRow down, every column, not those that see the disc itself.
std::vector<uint8_t> region_of(const Vec3& eye)
{
    std::vector<uint8_t> in(static_cast<std::size_t>(kWidth) * kHeight, 0);
    for (uint32_t y = kFirstRow; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            core::at(in, (static_cast<std::size_t>(y) * kWidth) + x) = sees_disc(eye, x, y) ? 0 : 1;
        }
    }
    return in;
}

// (round ALBEDO) The pixels from `eye` whose view ray meets the floor inside the layer's square (a margin in from its
// edges) and doesn't see the disc.
std::vector<uint8_t> layer_region(const Vec3& eye)
{
    constexpr double kMargin = 0.8;
    std::vector<uint8_t> in(static_cast<std::size_t>(kWidth) * kHeight, 0);
    for (uint32_t y = 0; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            const Vec3 d = pixel_ray(eye, x + 0.5, y + 0.5);
            if (!(y_of(d) < 0.0) || sees_disc(eye, x, y)) {
                continue;
            }
            const double t = -y_of(eye) / y_of(d);
            const double fx = x_of(eye) + (t * x_of(d));
            const double fz = z_of(eye) + (t * z_of(d));
            core::at(in, (static_cast<std::size_t>(y) * kWidth) + x) =
                std::abs(fx) < kLayerHalf * kMargin && std::abs(fz) < kLayerHalf * kMargin ? 1 : 0;
        }
    }
    return in;
}

// Every pixel from kFirstRow down (a scene without the disc).
std::vector<uint8_t> rows_region()
{
    std::vector<uint8_t> in(static_cast<std::size_t>(kWidth) * kHeight, 0);
    std::fill(in.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(kFirstRow) * kWidth), in.end(), uint8_t{1});
    return in;
}

double region_mean(std::span<const std::array<float, 3>> image, std::span<const uint8_t> region)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < image.size() && i < region.size(); ++i) {
        if (core::at(region, i) != 0) {
            const std::array<float, 3>& c = core::at(image, i);
            sum += luma({core::at(c, 0), core::at(c, 1), core::at(c, 2)});
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<double>(count) : 0.0;
}

struct Answer {
    double mean = 0.0;
    double sigma = 0.0;
    std::vector<std::array<float, 3>> pixels; // (the mean of the batches, per pixel)
    uint32_t not_finite = 0;
};

// The reference's direct light from `eye`: one bounce, the emitting surfaces and the lamps alone, the material forced.
Answer reference(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes, const Vec3& eye,
                 const std::vector<rt::Emitter>& lamps, bool* ok, float roughness = kRoughness)
{
    constexpr int kBatches = 8;
    constexpr int kFrames = 4;
    Answer out;
    const rt::ViewDrawn view = view_from(eye);
    const std::vector<uint8_t> region = region_of(eye);
    std::vector<double> means;
    for (int batch = 0; batch < kBatches; ++batch) {
        vk::PathOverrides overrides;
        overrides.on = true;
        overrides.bounces = 1;
        overrides.samples_per_frame = 32;
        overrides.force_material = true;
        overrides.roughness = roughness;
        overrides.f0 = kF0;
        overrides.albedo_scale = kAlbedo;
        overrides.lamps = lamps;
        overrides.lamps_surfaced.assign(lamps.size(), 0);
        overrides.light_kinds = path::kLightKindEmitters | path::kLightKindLamps;
        overrides.seed = 4242U + (static_cast<uint32_t>(batch) * 7919U);
        vk::set_path_overrides(overrides);
        for (int frame = 0; frame <= kFrames; ++frame) { // (the first gathers the light list)
            draw_frame(gpu, targets, meshes, view);
        }
        vk::PathAccumulation image;
        {
            vk::Backend& state = vk::backend();
            const std::scoped_lock lock(state.mutex);
            if (!vk::read_path_accumulation(state, &image) || image.width != kWidth || image.height != kHeight) {
                *ok = false;
                vk::set_path_overrides({});
                return out;
            }
        }
        out.not_finite += image.not_finite;
        means.push_back(region_mean(image.mean, region));
        if (out.pixels.empty()) {
            out.pixels.assign(image.mean.size(), {0.0F, 0.0F, 0.0F});
        }
        for (std::size_t i = 0; i < image.mean.size(); ++i) {
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(core::at(out.pixels, i), ch) += core::at(core::at(image.mean, i), ch) / kBatches;
            }
        }
    }
    vk::set_path_overrides({});
    for (const double m : means) {
        out.mean += m / kBatches;
    }
    double spread = 0.0;
    for (const double m : means) {
        spread += (m - out.mean) * (m - out.mean);
    }
    out.sigma = std::sqrt(spread / (kBatches - 1) / kBatches);
    return out;
}

// ReSTIR's estimate: `batches` runs (each its own seed, its history forgotten) of `frames` frames accumulated after
// `settle` frames (the emitters' list read back, the reservoirs filled). `camera(frame)` the eye a frame is drawn from
// (accumulated only where `counted(frame)`); `lamps_at(frame)` the lamps that frame.
struct RunPlan {
    int batches = 4;
    int frames = 128;
    int settle = 8;
    uint32_t candidates = 0;
    uint32_t spatial = 0xFFU;
    bool temporal = true;
    bool grid = true; // (round PT4c) the initial candidates from the light grid (false: the list by power)
    bool denoiser = true; // (round PT4d) permutation sampling and the boiling filter (restir_denoiser_glsl)
    bool guide = true;    // (round LD5) the light grid's visible lights guide the candidates (false: unguided)
    uint32_t samples = 0; // (round PICKS) independent samples a pixel, no reuse
    float roughness = kRoughness; // (round BR) every surface's
    std::function<Vec3(int)> camera;
    std::function<bool(int)> counted;
    std::function<std::vector<rt::Emitter>(int)> lamps_at;
    std::function<void(int, const vk::RestirAccumulation&)> each_frame; // (read back every counted frame when set)
};

Answer restir(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes, const RunPlan& plan,
              const std::vector<uint8_t>& region, bool* ok)
{
    Answer out;
    std::vector<double> means;
    for (int batch = 0; batch < plan.batches; ++batch) {
        vk::RestirOverrides overrides;
        overrides.on = true;
        overrides.roughness = plan.roughness;
        overrides.f0 = kF0;
        overrides.albedo_scale = kAlbedo;
        overrides.candidates = plan.candidates;
        overrides.spatial = plan.spatial;
        overrides.temporal = plan.temporal;
        overrides.grid = plan.grid;
        overrides.permutation = plan.denoiser;
        overrides.boiling_filter = plan.denoiser;
        overrides.guide = plan.guide;
        overrides.samples = plan.samples;
        overrides.seed = 977U + (static_cast<uint32_t>(batch) * 104729U);
        overrides.lamps = plan.lamps_at(0);
        overrides.lamps_surfaced.assign(overrides.lamps.size(), 0);
        vk::set_restir_overrides(overrides);
        vk::forget_restir_history();
        vk::set_restir_accumulate(false);
        for (int frame = -plan.settle; frame < plan.frames; ++frame) {
            if (frame == 0) {
                vk::restart_restir_accumulation();
            }
            const int at = std::max(frame, 0);
            overrides.lamps = plan.lamps_at(at);
            vk::set_restir_overrides(overrides);
            const bool counted = frame >= 0 && plan.counted(at);
            vk::set_restir_accumulate(counted);
            draw_frame(gpu, targets, meshes, view_from(plan.camera(at)));
            if (counted && plan.each_frame) {
                vk::RestirAccumulation image;
                vk::Backend& state = vk::backend();
                const std::scoped_lock lock(state.mutex);
                if (!vk::read_restir_accumulation(state, &image)) {
                    *ok = false;
                    break;
                }
                plan.each_frame(at, image);
            }
        }
        vk::RestirAccumulation image;
        {
            vk::Backend& state = vk::backend();
            const std::scoped_lock lock(state.mutex);
            if (!vk::read_restir_accumulation(state, &image) || image.width != kWidth || image.height != kHeight) {
                *ok = false;
                break;
            }
        }
        out.not_finite += image.not_finite;
        means.push_back(region_mean(image.mean, region));
        if (out.pixels.empty()) {
            out.pixels.assign(image.mean.size(), {0.0F, 0.0F, 0.0F});
        }
        for (std::size_t i = 0; i < image.mean.size(); ++i) {
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(core::at(out.pixels, i), ch) += core::at(core::at(image.mean, i), ch) / static_cast<float>(plan.batches);
            }
        }
    }
    vk::set_restir_overrides({});
    vk::set_restir_accumulate(true);
    const auto batches = static_cast<double>(std::max<std::size_t>(means.size(), 1));
    for (const double m : means) {
        out.mean += m / batches;
    }
    double spread = 0.0;
    for (const double m : means) {
        spread += (m - out.mean) * (m - out.mean);
    }
    out.sigma = means.size() > 1 ? std::sqrt(spread / (batches - 1.0) / batches) : 0.0;
    return out;
}

bool agrees(double got, double expected) { return std::abs(got - expected) <= kAgreement * std::abs(expected); }

// --- the lamps ------------------------------------------------------------------------------------------------------------

rt::Emitter lamp_at(const Vec3& at, float intensity, float core)
{
    rt::Emitter one;
    one.position = {static_cast<float>(x_of(at)), static_cast<float>(y_of(at)), static_cast<float>(z_of(at))};
    one.size = 1.0F;
    one.colour = {1.0F, 1.0F, 1.0F};
    one.intensity = intensity;
    one.reach = 6000.0F;
    one.core = core;
    return one;
}

// 32 lamps: one bright (20) at `bright`, the rest dim and far round it, intensities over four decades.
std::vector<rt::Emitter> many_lamps(const Vec3& bright)
{
    std::vector<rt::Emitter> out{lamp_at(bright, 20.0F, 30.0F)};
    for (int i = 1; i < 32; ++i) {
        const double angle = 2.0 * kPi * i / 32.0;
        const double distance = 900.0 + (60.0 * i);
        out.push_back(lamp_at({distance * std::cos(angle), 200.0, distance * std::sin(angle)},
                              static_cast<float>(std::pow(10.0, -3.0 + (3.0 * (i % 8) / 7.0))), 12.0F));
    }
    return out;
}

// The exact direct light of `lamps` (nothing in their way) at `p` of normal `n` seen from `eye`: the lamp model
// (rt_lights.h lamp_geometry) on the light model (rt_brdf.h direct) - its luma.
double exact_light(const Vec3& eye, const Vec3& p, const Vec3& n, const std::vector<rt::Emitter>& lamps)
{
    brdf::Material m;
    m.albedo = {kAlbedo, kAlbedo, kAlbedo};
    m.f0 = {kF0, kF0, kF0};
    m.roughness = kRoughness;
    const auto floats = [](const Vec3& v) {
        return std::array<float, 3>{static_cast<float>(x_of(v)), static_cast<float>(y_of(v)), static_cast<float>(z_of(v))};
    };
    const auto vec = [](const Vec3& a) {
        return brdf::Vec3{static_cast<float>(x_of(a)), static_cast<float>(y_of(a)), static_cast<float>(z_of(a))};
    };
    const Vec3 v = unit(sub(eye, p));
    Rgb light{};
    for (const rt::Emitter& lamp : lamps) {
        const rt::LampShape shape{.position = lamp.position,
                                  .shape = lamp.shape,
                                  .axis = lamp.axis,
                                  .half_length = lamp.half_length,
                                  .core = lamp.core,
                                  .reach = lamp.reach};
        std::array<float, 3> toward{};
        const float g = rt::lamp_geometry(shape, floats(p), floats(n), &toward);
        const Vec3 to{core::at(toward, 0) - x_of(p), core::at(toward, 1) - y_of(p), core::at(toward, 2) - z_of(p)};
        const Vec3 l = unit(to);
        const double cosine = dot(n, l);
        if (!(g > 0.0F) || !(cosine > 1.0e-4)) {
            continue;
        }
        const float per = lamp.intensity * g / static_cast<float>(cosine);
        const brdf::Rgb f = brdf::direct(m, vec(n), vec(v), vec(l),
                                         {per * core::at(lamp.colour, 0), per * core::at(lamp.colour, 1), per * core::at(lamp.colour, 2)});
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(light, ch) += core::at(f, ch);
        }
    }
    return luma(light);
}

// ... on the floor at the region's pixels from `eye`: the mean luma.
double exact_floor_light(const Vec3& eye, const std::vector<rt::Emitter>& lamps, const std::vector<uint8_t>& region)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (uint32_t y = 0; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            if (core::at(region, (static_cast<std::size_t>(y) * kWidth) + x) == 0) {
                continue;
            }
            const Vec3 d = pixel_ray(eye, x + 0.5, y + 0.5);
            const Vec3 p = add(eye, mul(d, -y_of(eye) / y_of(d)));
            sum += exact_light(eye, {x_of(p), 0.0, z_of(p)}, {0.0, 1.0, 0.0}, lamps);
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<double>(count) : 0.0;
}

// (round PT4c) The lamps' light a white diffuser on the floor gets at pixel `i` from `eye` (nothing in the way): what the
// game's inputs carry - the lamp model alone (the luma; the lamps are white).
double exact_floor_lamps(const Vec3& eye, const std::vector<rt::Emitter>& lamps, std::size_t i)
{
    const Vec3 d = pixel_ray(eye, static_cast<double>(i % kWidth) + 0.5, static_cast<double>(i / kWidth) + 0.5);
    const Vec3 p = add(eye, mul(d, -y_of(eye) / y_of(d)));
    const std::array<float, 3> at{static_cast<float>(x_of(p)), 0.0F, static_cast<float>(z_of(p))};
    double light = 0.0;
    for (const rt::Emitter& lamp : lamps) {
        const rt::LampShape shape{.position = lamp.position,
                                  .shape = lamp.shape,
                                  .axis = lamp.axis,
                                  .half_length = lamp.half_length,
                                  .core = lamp.core,
                                  .reach = lamp.reach};
        std::array<float, 3> toward{};
        const float g = rt::lamp_geometry(shape, at, {0.0F, 1.0F, 0.0F}, &toward);
        if (g > 0.0F) {
            light += static_cast<double>(lamp.intensity * g) *
                     luma({core::at(lamp.colour, 0), core::at(lamp.colour, 1), core::at(lamp.colour, 2)});
        }
    }
    return light;
}

// --- the checks --------------------------------------------------------------------------------------------------------------

void check_device(render::Gpu& gpu, Tally* tally)
{
    Targets targets;
    std::array<SceneMesh, 3> meshes{};
    const bool made = make_targets(gpu, &targets) && make_mesh(gpu, floor_triangles(), false, &meshes.at(0)) &&
                      make_mesh(gpu, disc_triangles(), true, &meshes.at(1)) &&
                      make_mesh(gpu, wall_triangles(), false, &meshes.at(2));
    tally->check(made, "the scene made (a floor; a disc of 16 emitting triangles with a light store; a wall)");
    if (!made) {
        release_targets(gpu, targets);
        return;
    }
    const std::span<const SceneMesh> everything(meshes);
    const std::span<const SceneMesh> floor_only(meshes.data(), 1);
    bool read = true;
    uint32_t not_finite = 0;

    // the still scene's lamps: a few of very different power, round the disc, some behind the wall
    const std::vector<rt::Emitter> still_lamps{lamp_at({300.0, 180.0, -200.0}, 6.0F, 20.0F),
                                               lamp_at({-200.0, 120.0, 400.0}, 12.0F, 25.0F),
                                               lamp_at({150.0, 60.0, 360.0}, 3.0F, 10.0F),
                                               lamp_at({-500.0, 250.0, -300.0}, 0.05F, 10.0F),
                                               lamp_at({900.0, 200.0, 500.0}, 0.5F, 15.0F)};
    const auto still = [&still_lamps](int /*frame*/) { return still_lamps; };

    // 1. the still scene
    text::print("still scene (a floor, the emitting disc, a wall, 5 lamps), %ux%u:\n", kWidth, kHeight);
    const std::vector<uint8_t> region_a = region_of(kEyeA);
    const Answer ref_a = reference(gpu, targets, everything, kEyeA, still_lamps, &read);
    not_finite += ref_a.not_finite;
    RunPlan plan;
    plan.camera = [](int /*frame*/) { return kEyeA; };
    plan.counted = [](int /*frame*/) { return true; };
    plan.lamps_at = still;
    const Answer full = restir(gpu, targets, everything, plan, region_a, &read);
    not_finite += full.not_finite;
    const vk::RestirStats stats = vk::restir_stats();
    tally->check(read && stats.list_ready && stats.listed == static_cast<uint32_t>(kDiscSides),
                 text::format("the emitting triangles listed by the shared scan: %u (the disc's %d); %u lamps", stats.listed,
                              kDiscSides, stats.lamps));
    // (round lightdrop) the world's emission written again while the level's first light comes in (the relit store's, over
    // seconds): the emitters' list in use is kept - it names the same triangles - while the rescan runs and is taken in;
    // it never goes empty (BO's street lamps, emitting surfaces, were dark for the frames of each rescan)
    {
        RunPlan rewritten = plan;
        rewritten.batches = 1;
        rewritten.frames = 40;
        rewritten.settle = 8;
        int calls = 0;
        int empty_frames = 0;
        const int first_rewrite = rewritten.settle + 2;
        rewritten.lamps_at = [&](int /*frame*/) {
            ++calls;
            if (calls > first_rewrite) {
                if (calls % 3 == 0) {
                    rt::note_store_emission_written();
                }
                if (!vk::restir_stats().list_ready) {
                    ++empty_frames;
                }
            }
            return still_lamps;
        };
        const Answer again = restir(gpu, targets, everything, rewritten, region_a, &read);
        not_finite += again.not_finite;
        tally->check(read && calls > first_rewrite + 20 && empty_frames == 0 && vk::restir_stats().listed == static_cast<uint32_t>(kDiscSides),
                     text::format("the emission rewritten every 3rd frame: the list kept in use through every rescan (%d of %d frames "
                                  "without one), %u triangles listed",
                                  empty_frames, calls - first_rewrite, vk::restir_stats().listed));
    }
    tally->check(read && agrees(full.mean, ref_a.mean),
                 text::format("still: ReSTIR (temporal + spatial) %.5f +- %.5f, the reference %.5f +- %.5f (%+.2f %%)",
                              full.mean, full.sigma, ref_a.mean, ref_a.sigma,
                              100.0 * (full.mean - ref_a.mean) / std::max(ref_a.mean, 1e-12)));
    // (round U0 COLOUR) the grey card: the still scene's lamps and disc are white and its surfaces grey - its direct light
    // neutral, each channel's mean within 1 % of the others' (ReSTIR's and the reference's): no route turns a hue
    {
        const auto spread_of = [&region_a](const Answer& answer, std::array<double, 3>* means) {
            for (std::size_t ch = 0; ch < 3; ++ch) {
                double sum = 0.0;
                std::size_t count = 0;
                for (std::size_t i = 0; i < answer.pixels.size() && i < region_a.size(); ++i) {
                    if (core::at(region_a, i) != 0) {
                        sum += static_cast<double>(core::at(core::at(answer.pixels, i), ch));
                        ++count;
                    }
                }
                core::at(*means, ch) = count > 0 ? sum / static_cast<double>(count) : 0.0;
            }
            const double most = std::max({means->at(0), means->at(1), means->at(2)});
            const double least = std::min({means->at(0), means->at(1), means->at(2)});
            return most > 0.0 ? (most - least) / most : 1.0;
        };
        std::array<double, 3> got{};
        std::array<double, 3> want{};
        const double spread_got = spread_of(full, &got);
        const double spread_want = spread_of(ref_a, &want);
        tally->check(read && spread_got <= 0.01 && spread_want <= 0.01,
                     text::format("the grey card's direct light r / g / b: ReSTIR %.5f / %.5f / %.5f (spread %.3f %%), the "
                                  "reference %.5f / %.5f / %.5f (%.3f %%; each within 1 %%)",
                                  got[0], got[1], got[2], 100.0 * spread_got, want[0], want[1], want[2], 100.0 * spread_want));
    }
    plan.spatial = 0;
    plan.temporal = false;
    const Answer alone = restir(gpu, targets, everything, plan, region_a, &read);
    not_finite += alone.not_finite;
    tally->check(read && agrees(alone.mean, ref_a.mean),
                 text::format("still: the initial candidates alone (no reuse) %.5f +- %.5f (%+.2f %%)", alone.mean,
                              alone.sigma, 100.0 * (alone.mean - ref_a.mean) / std::max(ref_a.mean, 1e-12)));
    // (round PICKS) independent samples a pixel, each with its own ray, no reuse: the reference's light too
    for (const uint32_t samples : {1U, 4U}) {
        plan.samples = samples;
        const Answer apart = restir(gpu, targets, everything, plan, region_a, &read);
        not_finite += apart.not_finite;
        tally->check(read && agrees(apart.mean, ref_a.mean),
                     text::format("still: %u independent samples a pixel %.5f +- %.5f (%+.2f %%)", samples, apart.mean, apart.sigma,
                                  100.0 * (apart.mean - ref_a.mean) / std::max(ref_a.mean, 1e-12)));
    }
    plan.samples = 0;
    plan.spatial = 0xFFU;
    plan.temporal = true;
    // (round BR) a glossy floor: the lights' specular is ReSTIR DI's (sampled on the lights, written over E into the
    // specular input - here taken back as the shading does, E x it, with the diffuse light) - the reference's direct light
    {
        constexpr float kGlossy = 0.2F;
        const Answer ref_g = reference(gpu, targets, everything, kEyeA, still_lamps, &read, kGlossy);
        not_finite += ref_g.not_finite;
        plan.roughness = kGlossy;
        const Answer glossy = restir(gpu, targets, everything, plan, region_a, &read);
        not_finite += glossy.not_finite;
        plan.roughness = kRoughness;
        tally->check(read && agrees(glossy.mean, ref_g.mean),
                     text::format("glossy floor (roughness %.2f): ReSTIR diffuse + E x its specular input %.5f +- %.5f, the "
                                  "reference's direct light %.5f +- %.5f (%+.2f %%; the reference %+.1f %% against roughness %.2f)",
                                  static_cast<double>(kGlossy), glossy.mean, glossy.sigma, ref_g.mean, ref_g.sigma,
                                  100.0 * (glossy.mean - ref_g.mean) / std::max(ref_g.mean, 1e-12),
                                  100.0 * (ref_g.mean - ref_a.mean) / std::max(ref_a.mean, 1e-12),
                                  static_cast<double>(kRoughness)));
    }
    // the shadowed part on its own (the wall's shadow: the reuse across a shadow's edge stays unbiased)
    {
        std::vector<uint8_t> shade(region_a.size(), 0);
        std::size_t count = 0;
        for (std::size_t i = 0; i < region_a.size(); ++i) {
            const std::array<float, 3>& r = core::at(ref_a.pixels, i);
            // pixels darker than half the region's mean: in the wall's shadow or far from the lights
            if (core::at(region_a, i) != 0 && luma({core::at(r, 0), core::at(r, 1), core::at(r, 2)}) < 0.5 * ref_a.mean) {
                core::at(shade, i) = 1;
                ++count;
            }
        }
        const double got = region_mean(full.pixels, shade);
        const double expected = region_mean(ref_a.pixels, shade);
        tally->check(read && count > 100 && std::abs(got - expected) <= 0.05 * expected,
                     text::format("still, the %zu dim pixels (shadow edges, the far floor): ReSTIR %.5f, the reference "
                                  "%.5f (%+.2f %%; within 5 %% - fewer pixels, more noise)",
                                  count, got, expected, 100.0 * (got - expected) / std::max(expected, 1e-12)));
    }

    // 2. disocclusion: the camera between two views every frame
    text::print("disocclusion (the camera swapped between two views every frame, the wall hiding other floor from each):\n");
    RunPlan swap = plan;
    swap.frames = 256;
    swap.camera = [](int frame) { return frame % 2 == 0 ? kEyeA : kEyeB; };
    swap.counted = [](int frame) { return frame % 2 == 0; };
    const Answer swapped = restir(gpu, targets, everything, swap, region_a, &read);
    not_finite += swapped.not_finite;
    tally->check(read && agrees(swapped.mean, ref_a.mean),
                 text::format("swapped views: ReSTIR in the first view %.5f +- %.5f, the reference %.5f (%+.2f %%)",
                              swapped.mean, swapped.sigma, ref_a.mean,
                              100.0 * (swapped.mean - ref_a.mean) / std::max(ref_a.mean, 1e-12)));

    // 3. a moving light among many of very different power
    text::print("a moving light (the brightest of 32 lamps circling, the floor alone):\n");
    const auto bright_at = [](int frame) {
        const double angle = 0.05 * frame;
        return Vec3{300.0 * std::cos(angle), 260.0, 300.0 * std::sin(angle)};
    };
    const std::vector<uint8_t> floor_region = rows_region(); // (no disc in this scene: every row from kFirstRow)
    RunPlan moving = plan;
    moving.batches = 2;
    moving.frames = 256;
    moving.lamps_at = [&bright_at](int frame) { return many_lamps(bright_at(frame)); };
    double exact = 0.0;
    for (int frame = 0; frame < moving.frames; ++frame) {
        exact += exact_floor_light(kEyeA, many_lamps(bright_at(frame)), floor_region) / moving.frames;
    }
    const Answer moved = restir(gpu, targets, floor_only, moving, floor_region, &read);
    not_finite += moved.not_finite;
    tally->check(read && agrees(moved.mean, exact),
                 text::format("moving: ReSTIR over the frames %.5f +- %.5f, the exact light's mean %.5f (%+.2f %%)",
                              moved.mean, moved.sigma, exact, 100.0 * (moved.mean - exact) / std::max(exact, 1e-12)));

    // 4. many lights of very different power: the per-frame error with the reuse and with the light list alone
    text::print("32 lamps over four decades, standing still: the per-frame error against the exact light:\n");
    const std::vector<rt::Emitter> fixed = many_lamps(bright_at(0));
    // the exact light per pixel (the floor alone - nothing in the way)
    std::vector<double> truth(static_cast<std::size_t>(kWidth) * kHeight, 0.0);
    for (std::size_t i = 0; i < truth.size(); ++i) {
        if (core::at(floor_region, i) == 0) {
            continue;
        }
        std::vector<uint8_t> one(floor_region.size(), 0);
        core::at(one, i) = 1;
        core::at(truth, i) = exact_floor_light(kEyeA, fixed, one);
    }
    const auto frame_error = [&](const RunPlan& base, double* mean_out) {
        RunPlan p = base;
        p.batches = 1;
        p.frames = 48;
        p.settle = 16;
        p.lamps_at = [&fixed](int /*frame*/) { return fixed; };
        double error = 0.0;
        int frames = 0;
        p.each_frame = [&](int /*frame*/, const vk::RestirAccumulation& image) {
            double sum = 0.0;
            std::size_t count = 0;
            for (std::size_t i = 0; i < image.last.size() && i < truth.size(); ++i) {
                if (core::at(floor_region, i) == 0) {
                    continue;
                }
                const std::array<float, 3>& c = core::at(image.last, i);
                const double d = luma({core::at(c, 0), core::at(c, 1), core::at(c, 2)}) - core::at(truth, i);
                sum += d * d;
                ++count;
            }
            error += count > 0 ? sum / static_cast<double>(count) : 0.0;
            ++frames;
        };
        const Answer got = restir(gpu, targets, floor_only, p, floor_region, &read);
        not_finite += got.not_finite;
        *mean_out = got.mean;
        return frames > 0 ? error / frames : 0.0;
    };
    double truth_mean = 0.0;
    std::size_t truth_count = 0;
    for (std::size_t i = 0; i < truth.size(); ++i) {
        if (core::at(floor_region, i) != 0) {
            truth_mean += core::at(truth, i);
            ++truth_count;
        }
    }
    truth_mean /= static_cast<double>(std::max<std::size_t>(truth_count, 1));
    RunPlan list_alone = plan;
    list_alone.candidates = 1;
    list_alone.spatial = 0;
    list_alone.temporal = false;
    double mean_reuse = 0.0;
    double mean_alone = 0.0;
    const double mse_reuse = frame_error(plan, &mean_reuse);
    const double mse_alone = frame_error(list_alone, &mean_alone);
    tally->check(read && mse_reuse > 0.0 && mse_reuse * 4.0 < mse_alone,
                 text::format("per-frame mean squared error: ReSTIR %.4g, the light list alone (one light a pixel, no reuse) "
                              "%.4g - x %.3g (relative RMS %.3f / %.3f of the mean %.5f)",
                              mse_reuse, mse_alone, mse_alone > 0.0 ? mse_reuse / mse_alone : 0.0,
                              std::sqrt(mse_reuse) / std::max(truth_mean, 1e-12),
                              std::sqrt(mse_alone) / std::max(truth_mean, 1e-12), truth_mean));
    tally->check(read && agrees(mean_reuse, truth_mean) && agrees(mean_alone, truth_mean),
                 text::format("32 lamps still: ReSTIR %.5f, the light list alone %.5f, exact %.5f", mean_reuse,
                              mean_alone, truth_mean));
    // 5. (round PT4b) a lamp drawn in a texture: the disc's emission on 1 in 64 texels (the store's lamp-texel flag), no
    // lamps - its triangles' light is the texels', not their mean: the target the exact emission (a sample's weight what
    // it brings), every triangle listed though the scan's points miss its few lamp texels (none lost)
    text::print("a lamp drawn in a texture (the disc emitting on 1 in %u texels), no lamps:\n",
                kLampTexelEvery * kLampTexelEvery);
    {
        render::GpuTexture* const texture = make_lamp_texture(gpu);
        std::array<SceneMesh, 3> textured{};
        const bool built = texture != nullptr && make_mesh(gpu, floor_triangles(), false, &textured.at(0)) &&
                           make_mesh(gpu, disc_triangles(), true, &textured.at(1), texture) &&
                           make_mesh(gpu, wall_triangles(), false, &textured.at(2));
        tally->check(built, "the textured lamp's scene made");
        if (built) {
            const std::span<const SceneMesh> scene(textured);
            const std::vector<rt::Emitter> none;
            const Answer ref_t = reference(gpu, targets, scene, kEyeA, none, &read);
            not_finite += ref_t.not_finite;
            RunPlan lamp_plan = plan;
            lamp_plan.lamps_at = [&none](int /*frame*/) { return none; };
            const Answer got = restir(gpu, targets, scene, lamp_plan, region_a, &read);
            not_finite += got.not_finite;
            const vk::RestirStats listed = vk::restir_stats();
            tally->check(read && listed.listed == static_cast<uint32_t>(kDiscSides),
                         text::format("every emitting triangle listed (%u of the disc's %d; %u emitting at a corner) - "
                                      "none lost for want of a lamp texel at the scan's points",
                                      listed.listed, kDiscSides, listed.candidates));
            tally->check(read && agrees(got.mean, ref_t.mean),
                         text::format("textured lamp: ReSTIR %.5f +- %.5f, the reference %.5f +- %.5f (%+.2f %%)", got.mean,
                                      got.sigma, ref_t.mean, ref_t.sigma,
                                      100.0 * (got.mean - ref_t.mean) / std::max(ref_t.mean, 1e-12)));
            // the per-frame error against the reference's pixels: a sample's weight what it brings - no reservoir
            // keeping a point between the lamp texels (black) or one on them at the triangle's mean's weight (white)
            RunPlan p = lamp_plan;
            p.batches = 1;
            p.frames = 48;
            p.settle = 16;
            double error = 0.0;
            double lamp_sum = 0.0;
            std::size_t lamp_count = 0;
            for (std::size_t i = 0; i < region_a.size(); ++i) {
                if (core::at(region_a, i) != 0) {
                    const std::array<float, 3>& c = core::at(ref_t.pixels, i);
                    lamp_sum += luma({core::at(c, 0), core::at(c, 1), core::at(c, 2)});
                    ++lamp_count;
                }
            }
            const double lamp_mean = lamp_sum / static_cast<double>(std::max<std::size_t>(lamp_count, 1));
            int frames = 0;
            p.each_frame = [&](int /*frame*/, const vk::RestirAccumulation& image) {
                double sum = 0.0;
                std::size_t count = 0;
                for (std::size_t i = 0; i < image.last.size() && i < region_a.size(); ++i) {
                    if (core::at(region_a, i) == 0) {
                        continue;
                    }
                    const std::array<float, 3>& c = core::at(image.last, i);
                    const std::array<float, 3>& r = core::at(ref_t.pixels, i);
                    const double d = luma({core::at(c, 0), core::at(c, 1), core::at(c, 2)}) -
                                     luma({core::at(r, 0), core::at(r, 1), core::at(r, 2)});
                    sum += d * d;
                    ++count;
                }
                error += count > 0 ? sum / static_cast<double>(count) : 0.0;
                ++frames;
            };
            const Answer per_frame = restir(gpu, targets, scene, p, region_a, &read);
            not_finite += per_frame.not_finite;
            const double rms = frames > 0 ? std::sqrt(error / frames) / std::max(lamp_mean, 1e-12) : 0.0;
            tally->check(read && frames > 0 && rms < kTexturedLampRms,
                         text::format("textured lamp: per-frame relative RMS error %.3f of the mean %.5f (under %.2f)", rms,
                                      lamp_mean, kTexturedLampRms));
            // (round NEARGLOW) the same by independent samples (the game's under Ray Reconstruction): picked by the
            // triangle's stored glow near the point, each bringing its point's own texel
            RunPlan own = lamp_plan;
            own.temporal = false;
            own.spatial = 0;
            own.samples = 1;
            const Answer apart = restir(gpu, targets, scene, own, region_a, &read);
            not_finite += apart.not_finite;
            tally->check(read && agrees(apart.mean, ref_t.mean),
                         text::format("textured lamp: 1 independent sample a pixel %.5f +- %.5f (%+.2f %%)", apart.mean,
                                      apart.sigma, 100.0 * (apart.mean - ref_t.mean) / std::max(ref_t.mean, 1e-12)));
            p.temporal = false;
            p.spatial = 0;
            p.samples = 1;
            error = 0.0;
            frames = 0;
            const Answer apart_frames = restir(gpu, targets, scene, p, region_a, &read);
            not_finite += apart_frames.not_finite;
            const double apart_rms = frames > 0 ? std::sqrt(error / frames) / std::max(lamp_mean, 1e-12) : 0.0;
            tally->check(read && frames > 0,
                         text::format("textured lamp: 1 independent sample's per-frame relative RMS error %.3f", apart_rms));
        }
        for (SceneMesh& mesh : textured) {
            release_mesh(gpu, &mesh);
        }
        if (texture != nullptr) {
            gpu.release_texture(texture);
        }
    }

    // 6. (round PT4c) a still scene lit by a few dim lamps near the floor among many bright ones far away (a level at
    // night: the courtyard's lamps among the whole level's): the frame-to-frame variation of each pixel (what a still
    // picture boils with) with the light grid and with the list by power, and both means against the exact light
    text::print("4 dim lamps near among 120 bright far away, standing still: each pixel's variation over the frames:\n");
    {
        std::vector<rt::Emitter> field;
        for (int i = 0; i < 4; ++i) {
            const double angle = (2.0 * kPi * i / 4.0) + 0.4;
            field.push_back(lamp_at({250.0 * std::cos(angle), 120.0, 250.0 * std::sin(angle)}, 1.0F, 20.0F));
        }
        for (int i = 0; i < 120; ++i) {
            const double angle = 2.0 * kPi * i / 120.0;
            const double distance = 2500.0 + (27.0 * i);
            field.push_back(lamp_at({distance * std::cos(angle), 300.0, distance * std::sin(angle)}, 5.0F, 30.0F));
        }
        std::vector<double> exact_px(static_cast<std::size_t>(kWidth) * kHeight, 0.0);
        double exact_mean = 0.0;
        std::size_t exact_count = 0;
        for (std::size_t i = 0; i < exact_px.size(); ++i) {
            if (core::at(floor_region, i) == 0) {
                continue;
            }
            std::vector<uint8_t> one(floor_region.size(), 0);
            core::at(one, i) = 1;
            core::at(exact_px, i) = exact_floor_lamps(kEyeA, field, i);
            exact_mean += core::at(exact_px, i);
            ++exact_count;
        }
        exact_mean /= static_cast<double>(std::max<std::size_t>(exact_count, 1));
        struct Variation {
            double temporal = 0.0; // each pixel's standard deviation over the frames (RMS over the pixels) / the mean
            double error = 0.0;    // each frame's RMS error against the exact light / the mean
            double mean = 0.0;
            // (round PT4d) what a temporal denoiser makes of it: each pixel's running average over the frames (history
            // weight 1 - kDenoiserBlend - a temporal accumulator's), its standard deviation over the frames after it has
            // settled (RMS over the pixels) / the mean; and the error's correlation from one frame to the next (each
            // pixel's deviation from its mean, summed over the pixels) - 0 for noise the accumulator averages, 1 for an
            // error it keeps as picture
            double denoised = 0.0;
            double correlation = 0.0;
            double mean_sigma = 0.0; // (round PX) the standard error of `mean` - the spread of the runs' means / sqrt(runs)
        };
        constexpr int kVariationFrames = 160;
        constexpr int kDenoiserSettle = 32;
        constexpr double kDenoiserBlend = 0.1;
        // (round PX) the means set against the exact light are taken over kMeanRuns independent runs (each its own seed and
        // history). One run's 160 frames are correlated over the reservoirs' history (up to 20 frames): its mean's spread
        // run to run was 1.2 - 1.4 % with either list (seeds 1 - 6: grid -1.35 .. +1.19 %, by power -2.33 .. +1.04 %, both
        // centred on 0), against the 2 % asked - which run a check got hung on the frames counted before it (a new case
        // ahead of this one turned the list by power's +0.04 % into +2.76 %). Over 4 runs the standard error is about 0.65 %.
        constexpr int kMeanRuns = 4;
        const auto variation = [&](bool grid, int runs = 1) {
            RunPlan p = plan;
            p.grid = grid;
            p.batches = runs;
            p.frames = kVariationFrames;
            p.settle = 32;
            p.lamps_at = [&field](int /*frame*/) { return field; };
            std::vector<std::size_t> floor_pixels;
            for (std::size_t i = 0; i < exact_px.size(); ++i) {
                if (core::at(floor_region, i) != 0) {
                    floor_pixels.push_back(i);
                }
            }
            std::vector<std::vector<double>> series; // per frame, per floor pixel (the first run's)
            std::vector<double> run_means;           // each run's mean over its frames and the floor's pixels
            int run = -1;
            p.each_frame = [&](int frame, const vk::RestirAccumulation& image) {
                if (frame == 0) {
                    ++run;
                    run_means.push_back(0.0);
                }
                std::vector<double> values(floor_pixels.size(), 0.0);
                double sum = 0.0;
                for (std::size_t k = 0; k < floor_pixels.size(); ++k) {
                    const std::size_t i = core::at(floor_pixels, k);
                    core::at(values, k) = i < image.last_light.size() ? core::at(image.last_light, i) : 0.0;
                    sum += core::at(values, k);
                }
                run_means.back() += sum / static_cast<double>(std::max<std::size_t>(floor_pixels.size(), 1)) /
                                    static_cast<double>(kVariationFrames);
                if (run == 0) {
                    series.push_back(std::move(values));
                }
            };
            const Answer got = restir(gpu, targets, floor_only, p, floor_region, &read);
            not_finite += got.not_finite;
            Variation out;
            const auto frames = static_cast<double>(series.size());
            const auto pixels = static_cast<double>(std::max<std::size_t>(floor_pixels.size(), 1));
            const double scale = std::max(exact_mean, 1e-12);
            double variance = 0.0;
            double error = 0.0;
            double denoised_variance = 0.0;
            double lagged = 0.0;
            double squared = 0.0;
            for (std::size_t k = 0; k < floor_pixels.size() && series.size() > static_cast<std::size_t>(kDenoiserSettle) + 1;
                 ++k) {
                const double exact = core::at(exact_px, core::at(floor_pixels, k));
                double sum = 0.0;
                for (const std::vector<double>& frame : series) {
                    sum += core::at(frame, k);
                    error += (core::at(frame, k) - exact) * (core::at(frame, k) - exact);
                }
                const double m = sum / frames;
                out.mean += m / pixels;
                double average = core::at(series.front(), k);
                double before = 0.0;
                double ema_sum = 0.0;
                double ema_squares = 0.0;
                int ema_frames = 0;
                for (std::size_t f = 0; f < series.size(); ++f) {
                    const double v = core::at(core::at(series, f), k);
                    variance += (v - m) * (v - m) / frames;
                    squared += (v - m) * (v - m);
                    if (f > 0) {
                        lagged += (v - m) * before;
                    }
                    before = v - m;
                    average += kDenoiserBlend * (v - average);
                    if (f >= static_cast<std::size_t>(kDenoiserSettle)) {
                        ema_sum += average;
                        ema_squares += average * average;
                        ++ema_frames;
                    }
                }
                const double ema_mean = ema_sum / std::max(ema_frames, 1);
                denoised_variance += std::max(0.0, (ema_squares / std::max(ema_frames, 1)) - (ema_mean * ema_mean));
            }
            if (!run_means.empty()) {
                const auto runs_done = static_cast<double>(run_means.size());
                out.mean = 0.0;
                for (const double m : run_means) {
                    out.mean += m / runs_done;
                }
                double spread = 0.0;
                for (const double m : run_means) {
                    spread += (m - out.mean) * (m - out.mean);
                }
                out.mean_sigma = run_means.size() > 1 ? std::sqrt(spread / (runs_done - 1.0) / runs_done) : 0.0;
            }
            out.temporal = std::sqrt(variance / pixels) / scale;
            out.error = frames > 0.0 ? std::sqrt(error / (frames * pixels)) / scale : 0.0;
            out.denoised = std::sqrt(denoised_variance / pixels) / scale;
            out.correlation = squared > 0.0 ? lagged / squared : 0.0;
            return out;
        };
        const Variation with_grid = variation(true, kMeanRuns);
        const Variation by_power = variation(false, kMeanRuns);
        const bool kept_temporal = plan.temporal;
        const uint32_t kept_spatial = plan.spatial;
        const bool kept_denoiser = plan.denoiser;
        plan.denoiser = false;
        const Variation correlated = variation(true);
        plan.temporal = false;
        plan.spatial = 0;
        const Variation grid_alone = variation(true);
        const Variation power_alone = variation(false);
        plan.temporal = true;
        const Variation grid_temporal = variation(true);
        const Variation power_temporal = variation(false);
        plan.temporal = kept_temporal;
        plan.spatial = kept_spatial;
        plan.denoiser = kept_denoiser;
        const auto ratio = [](const Variation& a, const Variation& b) { return b.temporal > 0.0 ? a.temporal / b.temporal : 0.0; };
        tally->check(read && grid_alone.temporal > 0.0 && grid_alone.temporal * 2.0 < power_alone.temporal,
                     text::format("variation over the frames (each pixel's standard deviation / the mean), the initial "
                                  "candidates alone: light grid %.3f, the list by power %.3f (x %.2f)",
                                  grid_alone.temporal, power_alone.temporal, ratio(grid_alone, power_alone)));
        tally->check(read && grid_temporal.temporal > 0.0 && grid_temporal.temporal * 2.0 < power_temporal.temporal,
                     text::format("... with the temporal reuse: light grid %.3f, the list by power %.3f (x %.2f)",
                                  grid_temporal.temporal, power_temporal.temporal, ratio(grid_temporal, power_temporal)));
        tally->check(read && with_grid.temporal > 0.0 && with_grid.temporal < by_power.temporal,
                     text::format("... with the temporal and spatial reuse: light grid %.3f, the list by power %.3f (x %.2f); "
                                  "per-frame RMS error %.3f / %.3f",
                                  with_grid.temporal, by_power.temporal, ratio(with_grid, by_power), with_grid.error,
                                  by_power.error));
        tally->check(read && agrees(with_grid.mean, exact_mean) && agrees(by_power.mean, exact_mean),
                     text::format("near and far lamps still (%d runs each): light grid %.6f +- %.6f (%+.2f %%), the list by power %.6f +- %.6f (%+.2f %%), "
                                  "exact %.6f",
                                  kMeanRuns, with_grid.mean, with_grid.mean_sigma, 100.0 * (with_grid.mean - exact_mean) / std::max(exact_mean, 1e-12),
                                  by_power.mean, by_power.mean_sigma, 100.0 * (by_power.mean - exact_mean) / std::max(exact_mean, 1e-12),
                                  exact_mean));
        // 7. (round PT4d) the same as a temporal denoiser gets it: with permutation sampling and the boiling filter
        // (RTXDI's settings for a denoised output) against without - the error's frame-to-frame correlation and what a
        // running average (a denoiser's history) still varies by; the mean within 2 % of the exact light (the filter's
        // bias)
        text::print("the same through a temporal denoiser (running average, history weight %.2f):\n", 1.0 - kDenoiserBlend);
        tally->check(read && with_grid.correlation < correlated.correlation,
                     text::format("the error's frame-to-frame correlation: %.3f with permutation sampling + the boiling "
                                  "filter, %.3f without (temporal + spatial reuse, light grid)",
                                  with_grid.correlation, correlated.correlation));
        tally->check(read && with_grid.denoised > 0.0 && with_grid.denoised < correlated.denoised,
                     text::format("variation over the frames left after the running average: %.4f, without %.4f (x %.2f); "
                                  "raw %.3f / %.3f",
                                  with_grid.denoised, correlated.denoised,
                                  correlated.denoised > 0.0 ? with_grid.denoised / correlated.denoised : 0.0,
                                  with_grid.temporal, correlated.temporal));
        tally->check(read && agrees(with_grid.mean, exact_mean),
                     text::format("... the mean %.6f (%+.2f %%; without %+.2f %%), exact %.6f", with_grid.mean,
                                  100.0 * (with_grid.mean - exact_mean) / std::max(exact_mean, 1e-12),
                                  100.0 * (correlated.mean - exact_mean) / std::max(exact_mean, 1e-12), exact_mean));
    }

    // 8. (round LD5) a lamp seen through a small opening: the floor under a roof with a hole, lit only by a far lamp high
    // over the hole, 48 bright lamps just over the roof hiding it from every candidate's share (their unshadowed light ~200
    // x the far lamp's). The lit floor's mean over many frames guided by the light grid's visible lights and unguided -
    // both within 2 % (or 3 standard errors) of the exact light: the guide changes how the light is found, not how much;
    // each pixel's variation over the frames at least 2 x lower guided.
    text::print("a far lamp seen through a hole in a roof, 48 bright lamps hidden over it, standing still:\n");
    {
        SceneMesh roof;
        if (make_mesh(gpu, roof_triangles(), false, &roof)) {
            const std::array<SceneMesh, 2> roofed{core::at(meshes, 0), roof};
            const Vec3 far_lamp{0.0, 2400.0, 0.0};
            std::vector<rt::Emitter> opening{lamp_at(far_lamp, 5.0F, 30.0F)};
            for (int i = 0; i < 48; ++i) {
                const double angle = 2.0 * kPi * i / 48.0;
                const double distance = 250.0 + (10.0 * i);
                opening.push_back(lamp_at({distance * std::cos(angle), kRoofY + 50.0, distance * std::sin(angle)}, 5.0F, 20.0F));
            }
            // the floor's point under pixel i, and the lamps' light a white diffuser there gets through the hole (a lamp
            // is seen where the line to its point crosses the roof's plane inside the hole - `margin` of it)
            const auto floor_at = [](std::size_t i) {
                const Vec3 d = pixel_ray(kEyeA, static_cast<double>(i % kWidth) + 0.5, static_cast<double>(i / kWidth) + 0.5);
                return add(kEyeA, mul(d, -y_of(kEyeA) / y_of(d)));
            };
            const auto through_hole = [](const Vec3& p, const std::array<float, 3>& q, double margin) {
                const double qy = core::at(q, 1);
                if (!(qy > kRoofY)) {
                    return true;
                }
                const double t = kRoofY / qy;
                const double x = x_of(p) + (t * (core::at(q, 0) - x_of(p)));
                const double z = z_of(p) + (t * (core::at(q, 2) - z_of(p)));
                return std::abs(x) < kHoleHalf * margin && std::abs(z) < kHoleHalf * margin;
            };
            const auto light_at = [&opening, &through_hole](const Vec3& p, double margin, bool* far_seen) {
                const std::array<float, 3> at{static_cast<float>(x_of(p)), 0.0F, static_cast<float>(z_of(p))};
                double light = 0.0;
                for (std::size_t k = 0; k < opening.size(); ++k) {
                    const rt::Emitter& lamp = core::at(opening, k);
                    const rt::LampShape shape{.position = lamp.position, .shape = lamp.shape, .axis = lamp.axis,
                                              .half_length = lamp.half_length, .core = lamp.core, .reach = lamp.reach};
                    std::array<float, 3> toward{};
                    const float g = rt::lamp_geometry(shape, at, {0.0F, 1.0F, 0.0F}, &toward);
                    if (g > 0.0F && through_hole(p, toward, margin)) {
                        light += static_cast<double>(lamp.intensity * g);
                        if (k == 0 && far_seen != nullptr) {
                            *far_seen = true;
                        }
                    }
                }
                return light;
            };
            std::vector<uint8_t> lit(static_cast<std::size_t>(kWidth) * kHeight, 0);
            std::vector<std::size_t> lit_pixels;
            double exact_lit = 0.0;
            for (std::size_t i = 0; i < lit.size(); ++i) {
                const Vec3 d = pixel_ray(kEyeA, static_cast<double>(i % kWidth) + 0.5, static_cast<double>(i / kWidth) + 0.5);
                if (!(y_of(d) < 0.0)) {
                    continue;
                }
                bool inner = false; // (the far lamp seen through the hole's middle 0.8: no pixel at a shadow's edge)
                static_cast<void>(light_at(floor_at(i), 0.8, &inner));
                if (inner) {
                    core::at(lit, i) = 1;
                    lit_pixels.push_back(i);
                    exact_lit += light_at(floor_at(i), 1.0, nullptr);
                }
            }
            exact_lit /= static_cast<double>(std::max<std::size_t>(lit_pixels.size(), 1));
            struct Seen {
                double mean = 0.0;
                double sigma = 0.0;    // the runs' means' standard error
                double temporal = 0.0; // each pixel's standard deviation over the frames (RMS over the pixels) / the mean
            };
            constexpr int kRuns = 4;
            constexpr int kFrames = 160;
            const auto run = [&](bool guide, uint32_t samples = 0) {
                RunPlan p = plan;
                p.guide = guide;
                p.samples = samples;
                p.batches = kRuns;
                p.frames = kFrames;
                p.settle = 32;
                p.lamps_at = [&opening](int /*frame*/) { return opening; };
                std::vector<double> sums(lit_pixels.size(), 0.0);
                std::vector<double> squares(lit_pixels.size(), 0.0);
                std::vector<double> run_means;
                double variance = 0.0;
                p.each_frame = [&](int frame, const vk::RestirAccumulation& image) {
                    if (frame == 0) {
                        run_means.push_back(0.0);
                        std::fill(sums.begin(), sums.end(), 0.0);
                        std::fill(squares.begin(), squares.end(), 0.0);
                    }
                    double frame_sum = 0.0;
                    for (std::size_t k = 0; k < lit_pixels.size(); ++k) {
                        const std::size_t i = core::at(lit_pixels, k);
                        const double v = i < image.last_light.size() ? core::at(image.last_light, i) : 0.0;
                        core::at(sums, k) += v;
                        core::at(squares, k) += v * v;
                        frame_sum += v;
                    }
                    run_means.back() += frame_sum / static_cast<double>(std::max<std::size_t>(lit_pixels.size(), 1)) / kFrames;
                    if (frame == kFrames - 1) {
                        for (std::size_t k = 0; k < lit_pixels.size(); ++k) {
                            const double m = core::at(sums, k) / kFrames;
                            variance += std::max(0.0, (core::at(squares, k) / kFrames) - (m * m));
                        }
                    }
                };
                const Answer got = restir(gpu, targets, roofed, p, lit, &read);
                not_finite += got.not_finite;
                Seen out;
                const auto runs = static_cast<double>(std::max<std::size_t>(run_means.size(), 1));
                for (const double m : run_means) {
                    out.mean += m / runs;
                }
                double spread = 0.0;
                for (const double m : run_means) {
                    spread += (m - out.mean) * (m - out.mean);
                }
                out.sigma = run_means.size() > 1 ? std::sqrt(spread / (runs - 1.0) / runs) : 0.0;
                out.temporal = std::sqrt(variance / runs / static_cast<double>(std::max<std::size_t>(lit_pixels.size(), 1))) /
                               std::max(exact_lit, 1e-12);
                return out;
            };
            const Seen guided = run(true);
            const Seen unguided = run(false);
            const Seen apart = run(true, 4);
            const auto close_to_exact = [exact_lit](const Seen& seen) {
                return std::abs(seen.mean - exact_lit) <= std::max(kAgreement * exact_lit, 3.0 * seen.sigma);
            };
            tally->check(read && lit_pixels.size() > 100 && close_to_exact(guided) && close_to_exact(unguided),
                         text::format("the %zu pixels lit through the hole, %d runs of %d frames: guided %.6f +- %.6f (%+.2f %%), "
                                      "unguided %.6f +- %.6f (%+.2f %%), exact %.6f",
                                      lit_pixels.size(), kRuns, kFrames, guided.mean, guided.sigma,
                                      100.0 * (guided.mean - exact_lit) / std::max(exact_lit, 1e-12), unguided.mean,
                                      unguided.sigma, 100.0 * (unguided.mean - exact_lit) / std::max(exact_lit, 1e-12),
                                      exact_lit));
            tally->check(read && guided.temporal > 0.0 && guided.temporal * 2.0 < unguided.temporal,
                         text::format("... each pixel's variation over the frames / the mean: guided %.3f, unguided %.3f (x %.2f)",
                                      guided.temporal, unguided.temporal,
                                      unguided.temporal > 0.0 ? guided.temporal / unguided.temporal : 0.0));
            tally->check(read && close_to_exact(apart),
                         text::format("... 4 independent samples a pixel, no reuse: %.6f +- %.6f (%+.2f %%), variation %.3f", apart.mean,
                                      apart.sigma, 100.0 * (apart.mean - exact_lit) / std::max(exact_lit, 1e-12), apart.temporal));
        } else {
            tally->check(false, "the roof mesh made");
        }
        release_mesh(gpu, &roof);
    }

    // (round ALBEDO - round NOBIAS3's layer rule) a cut-out blended layer lying on the floor (the floor's material layer to
    // the camera's rays) lets the disc's light reach the floor under it: a light ray leaving the floor's face passes a
    // layer within the lift (ray_blocked's layer_of_origin, as seen_through's). Before NOBIAS3 the paint cut every light
    // off the asphalt under it. The light under the layer against the same pixels without it.
    {
        SceneMesh layer;
        render::GpuTexture* checker = make_checker_texture(gpu);
        if (checker != nullptr && make_mesh(gpu, layer_triangles(), false, &layer, nullptr, kLayerUvPerUnit)) {
            rt::Material paint;
            paint.colour = {1.0F, 1.0F, 1.0F, 1.0F};
            paint.texture = checker;
            paint.flags = rt::kTransparent | rt::kAlphaTested | rt::kTextureAlpha;
            paint.blend = kLayerBlend;
            paint.alpha_ref = kLayerAlphaRef;
            paint.filter = value::kFilterPoint;
            rt::ray_tracing()->set_material(layer.material, paint);
            layer.flags = rt::kWorld | rt::surface_instance_flags(rt::SurfaceClass::kCutOut, paint);
            const std::array<SceneMesh, 2> bare{core::at(meshes, 0), core::at(meshes, 1)};
            const std::array<SceneMesh, 3> painted{core::at(meshes, 0), core::at(meshes, 1), layer};
            const std::vector<uint8_t> under = layer_region(kEyeA);
            RunPlan disc_only = plan;
            disc_only.batches = 2;
            disc_only.frames = 64;
            disc_only.lamps_at = [](int /*frame*/) { return std::vector<rt::Emitter>{}; };
            const Answer without = restir(gpu, targets, bare, disc_only, under, &read);
            const Answer with = restir(gpu, targets, painted, disc_only, under, &read);
            not_finite += without.not_finite + with.not_finite;
            const double share = without.mean > 0.0 ? with.mean / without.mean : 0.0;
            tally->check(read && without.mean > 0.0 && share >= kLayerShareLeast,
                         text::format("a cut-out blended layer (a checker of holes) %.2f units over the floor: the disc's light under it %.6f, "
                                      "without it %.6f (x %.3f, at least %.2f)",
                                      kLayerLift, with.mean, without.mean, share, kLayerShareLeast));
        } else {
            tally->check(false, "the layer mesh made");
        }
        release_mesh(gpu, &layer);
        if (checker != nullptr) {
            gpu.release_texture(checker);
        }
    }

    tally->check(read && not_finite == 0, text::format("estimates not finite: %u", not_finite));
    tally->check(read, "every run read back");
    const vk::RestirStats after = vk::restir_stats();
    text::print("  the passes' device time: %.3f ms at %ux%u (the mean of the last %s)\n", after.gpu_ms, after.gpu_width,
                after.gpu_height, "64 passes");
    for (SceneMesh& mesh : meshes) {
        release_mesh(gpu, &mesh);
    }
    release_targets(gpu, targets);
}

// (round PHOTOMETRY) The white diffuser's light (E / pi, the light's unit) a level point `at` gets from a Lambertian
// polygon of radiance 1 over it (its corners `polygon`, any winding), facing up: Lambert's polygon formula, E = (L / 2)
// sum over the edges of the angle each subtends x the up component of its plane's normal.
double polygon_diffuser(const Vec3& at, std::span<const Vec3> polygon)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const Vec3 a = unit(sub(core::at(polygon, i), at));
        const Vec3 b = unit(sub(core::at(polygon, (i + 1) % polygon.size()), at));
        const double angle = std::acos(std::clamp(dot(a, b), -1.0, 1.0));
        sum += angle * y_of(unit(cross(a, b)));
    }
    return std::abs(sum) / 2.0 / kPi;
}

// (round PHOTOMETRY) The absolute light scale, end to end: a lamp of the level's light file (engine/gfx/light_file.h)
// given in lumens over its emitting area - the disc, its two faces, a white emission map - written into a light store as
// rt_light_world does (light_radiance over the unit's luminance, store_light), lit by ReSTIR DI (the lamps' light: a
// white diffuser's, what the game's inputs carry - RestirAccumulation::last_light), against the illuminance worked out
// on the processor: the lamp's luminance flux / (pi x area x faces) through Lambert's polygon formula, in lux - the
// light's unit x rt_sky.h unit_illuminance, the same factor the meter turns the frame into cd/m^2 with (vulkan_hdr.cpp
// meter_white: unit_illuminance / pi a unit of radiance). A grey card (18 %) there: 0.18 E / pi cd/m^2.
void check_photometry(render::Gpu& gpu, Tally* tally)
{
    text::print("photometry (a light file's lamp in lumens over a floor, the illuminance in lux against Lambert's):\n");
    constexpr double kMetresPerUnit = 0.0254; // (the world's units are inches)
    constexpr double kFlux = 2.0e6;          // (lm: a bank of stadium floods - the disc is 6 m across)
    const std::vector<Triangle> disc = disc_triangles();
    double area_m2 = 0.0;
    for (const Triangle& t : disc) {
        const Vec3 n = cross(sub(core::at(t.corners, 1), core::at(t.corners, 0)),
                             sub(core::at(t.corners, 2), core::at(t.corners, 0)));
        area_m2 += 0.5 * std::sqrt(dot(n, n)) * kMetresPerUnit * kMetresPerUnit;
    }
    rt::LightEntry entry;
    entry.rgb = {1.0F, 1.0F, 1.0F};
    entry.flux_lm = static_cast<float>(kFlux);
    entry.emitting_m2 = static_cast<float>(area_m2 * 2.0); // (as drawn: two faces, a white map - the pattern's mean 1)
    const double unit_lux = rt::unit_illuminance();
    const std::array<float, 3> radiance =
        rt::light_radiance(entry, entry.emitting_m2, static_cast<float>(unit_lux / kPi));
    const double luminance = static_cast<double>(rt::light_luminance(entry, entry.emitting_m2));
    Targets targets;
    std::array<SceneMesh, 2> meshes{};
    const bool made = make_targets(gpu, &targets) && make_mesh(gpu, floor_triangles(), false, &meshes.at(0)) &&
                      make_mesh(gpu, disc, true, &meshes.at(1), nullptr, 0.0, radiance);
    tally->check(made, "the scene made (a floor; the disc - a light file's lamp - in a light store)");
    if (!made) {
        for (SceneMesh& mesh : meshes) {
            release_mesh(gpu, &mesh);
        }
        release_targets(gpu, targets);
        return;
    }
    // the floor seen under the disc and round it: a block of pixels about the view's centre (the eye kEyeA looks at the
    // disc's foot; its rays there pass the disc's rim)
    std::vector<Vec3> polygon;
    for (int i = 0; i < kDiscSides; ++i) {
        const double a = 2.0 * kPi * i / kDiscSides;
        polygon.push_back({kDiscRadius * std::cos(a), kDiscHeight, kDiscRadius * std::sin(a)});
    }
    constexpr int kBlock = 6;
    std::vector<std::size_t> pixels;
    std::vector<double> expected; // (the white diffuser's light per pixel, the unit)
    for (int dy = -kBlock; dy <= kBlock; ++dy) {
        for (int dx = -kBlock; dx <= kBlock; ++dx) {
            const uint32_t x = (kWidth / 2) + static_cast<uint32_t>(dx);
            const uint32_t y = (kHeight / 2) + static_cast<uint32_t>(dy);
            const Vec3 d = pixel_ray(kEyeA, x + 0.5, y + 0.5);
            if (!(y_of(d) < 0.0) || sees_disc(kEyeA, x, y)) {
                continue;
            }
            const Vec3 at = add(kEyeA, mul(d, -y_of(kEyeA) / y_of(d)));
            pixels.push_back((static_cast<std::size_t>(y) * kWidth) + x);
            expected.push_back(polygon_diffuser(at, polygon) * luma({core::at(radiance, 0), core::at(radiance, 1),
                                                                     core::at(radiance, 2)}));
        }
    }
    std::vector<double> sums(pixels.size(), 0.0);
    int frames = 0;
    RunPlan plan;
    plan.batches = 2;
    plan.frames = 256;
    plan.camera = [](int /*frame*/) { return kEyeA; };
    plan.counted = [](int /*frame*/) { return true; };
    plan.lamps_at = [](int /*frame*/) { return std::vector<rt::Emitter>{}; };
    plan.each_frame = [&](int /*frame*/, const vk::RestirAccumulation& image) {
        for (std::size_t i = 0; i < pixels.size(); ++i) {
            if (core::at(pixels, i) < image.last_light.size()) {
                core::at(sums, i) += static_cast<double>(core::at(image.last_light, core::at(pixels, i)));
            }
        }
        ++frames;
    };
    bool read = true;
    const std::span<const SceneMesh> everything(meshes);
    (void)restir(gpu, targets, everything, plan, region_of(kEyeA), &read);
    double got = 0.0;
    double want = 0.0;
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        got += core::at(sums, i) / std::max(frames, 1);
        want += core::at(expected, i);
    }
    got /= static_cast<double>(std::max<std::size_t>(pixels.size(), 1));
    want /= static_cast<double>(std::max<std::size_t>(pixels.size(), 1));
    const double lux_got = got * unit_lux;
    const double lux_want = want * unit_lux;
    const double height_m = kDiscHeight * kMetresPerUnit;
    text::print("  the lamp: %.0f lm over %.2f m^2 x 2 faces - %.0f cd/m^2, %.4g in the light's unit (1 = %.0f cd/m^2); "
                "%.2f m over the floor\n",
                kFlux, area_m2, luminance, luma({core::at(radiance, 0), core::at(radiance, 1), core::at(radiance, 2)}),
                unit_lux / kPi, height_m);
    tally->check(read && frames > 0 && !pixels.empty() && std::abs(lux_got - lux_want) <= 0.03 * lux_want,
                 text::format("the floor under it (%zu pixels, %d frames): %.1f lux, Lambert's %.1f lux (%+.2f %%; within "
                              "3 %%) - a grey card there %.2f cd/m^2",
                              pixels.size(), frames, lux_got, lux_want, 100.0 * (lux_got - lux_want) / std::max(lux_want, 1e-12),
                              0.18 * lux_got / kPi));
    for (SceneMesh& mesh : meshes) {
        release_mesh(gpu, &mesh);
    }
    release_targets(gpu, targets);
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
        const SDL_DisplayID id = core::at(listed, chosen - 1);
        position = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(id));
    }
    SDL_free(ids);
    return position;
}

enum class Opened : uint8_t { kYes, kNoDevice, kNoRayQueries };
Opened open_device(const Options& options, SDL_Window* window)
{
    vk::set_context_options({.validation = options.validation,
                             .device_index = options.device,
                             .on_message = print_line,
                             .ray_tracing = true},
                            window);
    render::GpuContext& context = vk::gpu_context();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return Opened::kNoDevice;
    }
    const vk::Backend& state = vk::backend();
    text::print("validation layer: %s\n",
                state.context.validation_on() ? "on" : "off (not installed, or not asked for)");
    context.configure({.width = kWindowWidth,
                       .height = kWindowHeight,
                       .windowed = true,
                       .vsync = false,
                       .samples = 0,
                       .sample_quality = 0,
                       .colour_format = value::kFormatX8R8G8B8,
                       .depth_format = value::kFormatD24S8});
    const long made = context.create_device(
        {.width = kWindowWidth, .height = kWindowHeight, .hardware_vertices = true, .samples = 0, .sample_quality = 0});
    if (made != value::kResultOk) {
        text::print("create_device failed (%ld)\n", made);
        context.shutdown();
        return Opened::kNoDevice;
    }
    context.mark_ready();
    text::print("device: %s\n", context.adapter().description.data());
    if (!state.context.ray_tracing_enabled() || rt::ray_tracing() == nullptr) {
        text::print("this device has no ray queries - nothing to check\n");
        context.shutdown();
        return Opened::kNoRayQueries;
    }
    return Opened::kYes;
}

// (round RR4 - rt_brdf.h smooth_lift) A smooth mesh's light near its terminator: a sphere of few triangles with its
// vertices' own normals (the skater's body is such a mesh) beside a lamp that stands level with it, across the view -
// the terminator runs down the middle of what the camera sees. Where a triangle's plane has the lamp behind it and the
// shading normal has it in front (the wedge), the light was cut triangle by triangle - by ReSTIR DI and by the reference
// alike, so the reference was no evidence. The truth here is exact: the lamp model on the light model at each pixel's
// point with the normal the mesh gives there (the sphere's own - the corners' blended), nothing in the way: a convex
// smooth body shadows no point of itself the lamp is in front of. A sphere of many triangles (48 x 32, its wedge a
// quarter as wide) shows that this is what a fine mesh gets; the coarse one is held to the same, by the reference and
// by ReSTIR DI, as a world mesh (its own triangles in its light rays' way - the ray starts on the smooth surface) and
// as an object (an object's own rays leave the objects out). The same coarse sphere without normals is flat-shaded:
// the measure sees its triangles.
constexpr uint32_t kSmoothFvf = 0x152; // XYZ | NORMAL | DIFFUSE | TEX1
constexpr uint32_t kSmoothStride = 36; // the position, the normal at 12, the colour at 24, the uv at 28
constexpr uint32_t kSmoothNormalAt = 12;
constexpr uint32_t kSmoothColourAt = 24;
constexpr uint32_t kSmoothUvAt = 28;
constexpr double kSmoothRadius = 140.0;
const Vec3 kSmoothCentre{0.0, 150.0, 0.0};
const Vec3 kSmoothLamp{0.0, 150.0, 900.0};

// (round FLICK1) A surface right beside a small long fitting - TR22's wall under its lamp: the floor here, a lit strip
// kFittingWidth x kFittingLength at `height` over it (5 - 50 units in the level; lower here, down to under a ray's
// offset), seen from close. ReSTIR DI's light (the lamps' light alone, a white diffuser's) against Lambert's polygon
// formula in bands of distance from the fitting's edge - the candidates alone, each reuse alone, both with permutation
// sampling and the boiling filter as shipped: each band's long mean over the exact light (a bias), and how a band's
// mean moves from frame to frame and between 16-frame stretches (what a viewer sees pulse).
constexpr double kFittingHalfWidth = 2.0;
constexpr double kFittingHalfLength = 60.0;
const Vec3 kEyeNear{70.0, 45.0, 0.0};

// (`cuts` quads along its length - a level's fitting is 8 to 43 small triangles; `aside`: moved along x)
std::vector<Triangle> fitting_triangles(double height, int cuts = 1, double aside = 0.0)
{
    const double w = kFittingHalfWidth;
    std::vector<Triangle> out;
    for (int k = 0; k < cuts; ++k) {
        const double from = -kFittingHalfLength + (2.0 * kFittingHalfLength * k / cuts);
        const double to = -kFittingHalfLength + (2.0 * kFittingHalfLength * (k + 1) / cuts);
        out.push_back({.corners = {{{aside - w, height, from}, {aside + w, height, from}, {aside + w, height, to}}}});
        out.push_back({.corners = {{{aside - w, height, from}, {aside + w, height, to}, {aside - w, height, to}}}});
    }
    return out;
}

struct NearBand {
    double from = 0.0; // (the distance from the fitting's edge along the floor, units)
    double to = 0.0;
    std::vector<std::size_t> pixels;
    double exact = 0.0;         // (the band's mean)
    std::vector<double> frames; // (the band's mean each counted frame, every batch)
};

struct NearMode {
    const char* name = "";
    bool temporal = false;
    uint32_t spatial = 0;
    bool denoiser = false;
};

void check_near_fitting(render::Gpu& gpu, Tally* tally, bool every)
{
    text::print("a surface right beside a long fitting (the lamps' light against Lambert's polygon formula):\n");
    constexpr int kBatches = 2;
    constexpr int kFrames = 512;
    constexpr int kStretch = 16;
    constexpr double kNearAgreement = 0.03;
    // (a shade: an opaque strip hanging kShade of the height down from the fitting's near edge, longer than it - from a
    // point `beside` its foot the fitting's part x <= near edge - beside x kShade / (1 - kShade) is seen: a half shadow
    // 4 (1 - kShade) / kShade units wide, each pixel in it seeing its own share of the fitting)
    // (`cuts`: the fitting's quads; `hidden`: a second fitting of its own kHiddenAside to the side behind a wall that
    // hides all of it from every counted pixel - a lamp found by the candidates and never seen)
    struct Scene {
        double height;
        bool shaded;
        int cuts = 1;
        bool hidden = false;
        // (the game's case - TR22's doorway wall, where the shading's ray reaches its light in 3 to 14 % of frames: the
        // fitting ends at z = kSplitFittingEnd, a low wall stands across the floor at z = kSplitAt and kSplitLamps more
        // fittings hang beyond it from z = kSplitLampsFrom. The counted pixels, this side between kSplitFrom and
        // kSplitTo, see the far fitting and none of the near ones; the floor beyond the wall, in view over it, sees them
        // all - so a record of the lights seen from the surroundings can't tell the two sides apart)
        bool split = false;
        // (the split's bound: the fittings beyond the wall emit nothing, so every candidate is of the one light these
        // pixels see - what candidates that knew each pixel's seen lights exactly would give)
        bool only_seen = false;
    };
    constexpr double kSplitFittingEnd = -20.0;
    constexpr double kSplitFrom = 20.0;
    constexpr double kSplitTo = 30.0;
    constexpr double kSplitAt = 34.0;
    constexpr double kSplitWall = 12.0; // (its height: the lamps hidden from every counted pixel, the floor beyond seen over it)
    constexpr double kSplitLampsFrom = 44.0;
    constexpr int kSplitLamps = 5;
    constexpr uint32_t kBlock = 4; // (the split's pulse: blocks of kBlock x kBlock counted pixels)
    constexpr double kHiddenAside = -38.0;
    constexpr double kWallAt = -20.0;
    constexpr double kWallHeight = 400.0;
    constexpr double kShade = 0.1;
    constexpr double kShadeHalfLength = 300.0;
    constexpr std::array<Scene, 15> kScenes{{{50.0, false}, {20.0, false}, {5.0, false}, {1.0, false}, {0.1, false},
                                             {20.0, true}, {5.0, true},
                                             {5.0, false, 20}, {20.0, true, 20}, {5.0, true, 20}, // (40 triangles)
                                             {400.0, false, 20},                                  // (a lone lamp far off)
                                             {20.0, false, 20, true}, {20.0, true, 20, true},
                                             {20.0, false, 20, false, true}, {20.0, false, 20, false, true, true}}};
    constexpr std::array<double, 6> kEdges{0.5, 4.0, 8.0, 16.0, 32.0, 64.0};
    static constexpr std::array<NearMode, 6> kModes{{{"no reuse", false, 0, false},
                                                     {"temporal", true, 0, false},
                                                     {"temporal, permuted + boiling filter", true, 0, true},
                                                     {"spatial", false, 0xFFU, false},
                                                     {"both", true, 0xFFU, false},
                                                     {"both, permuted + boiling filter (shipped)", true, 0xFFU, true}}};
    Targets targets;
    if (!make_targets(gpu, &targets)) {
        tally->check(false, "the targets made");
        return;
    }
    bool read = true;
    // (the whole check: three heights and a shaded one, the candidates alone and as shipped; --case near: all)
    for (const Scene& scene : kScenes) {
        const double height = scene.height;
        if (!every && (height > 20.0 || height < 1.0 || (scene.shaded && height > 5.0) || (scene.cuts > 1 && !scene.shaded))) {
            continue;
        }
        std::array<SceneMesh, 6 + kSplitLamps> meshes{};
        std::vector<Triangle> fitting = fitting_triangles(height, scene.cuts);
        if (scene.split) {
            const double share = (kSplitFittingEnd + kFittingHalfLength) / (2.0 * kFittingHalfLength);
            for (Triangle& triangle : fitting) {
                for (Vec3& corner : triangle.corners) {
                    corner = {x_of(corner), y_of(corner), -kFittingHalfLength + ((z_of(corner) + kFittingHalfLength) * share)};
                }
            }
        }
        const double wh = 300.0;
        const std::vector<Triangle> wall{
            {.corners = {{{kWallAt, 0.0, -wh}, {kWallAt, 0.0, wh}, {kWallAt, kWallHeight, wh}}}},
            {.corners = {{{kWallAt, 0.0, -wh}, {kWallAt, kWallHeight, wh}, {kWallAt, kWallHeight, -wh}}}}};
        const double shade_foot = height * (1.0 - kShade);
        const double sx = kFittingHalfWidth;
        const std::vector<Triangle> shade{
            {.corners = {{{sx, shade_foot, -kShadeHalfLength}, {sx, shade_foot, kShadeHalfLength}, {sx, height, kShadeHalfLength}}}},
            {.corners = {{{sx, shade_foot, -kShadeHalfLength}, {sx, height, kShadeHalfLength}, {sx, height, -kShadeHalfLength}}}}};
        if (!make_mesh(gpu, floor_triangles(), false, &meshes.at(0)) || !make_mesh(gpu, fitting, true, &meshes.at(1)) ||
            (scene.shaded && !make_mesh(gpu, shade, false, &meshes.at(2))) ||
            (scene.hidden && (!make_mesh(gpu, wall, false, &meshes.at(3)) ||
                              !make_mesh(gpu, fitting_triangles(height, scene.cuts, kHiddenAside), true, &meshes.at(4)))) ||
            (scene.split && !make_mesh(gpu,
                                       {{.corners = {{{-wh, 0.0, kSplitAt}, {wh, 0.0, kSplitAt}, {wh, kSplitWall, kSplitAt}}}},
                                        {.corners = {{{-wh, 0.0, kSplitAt}, {wh, kSplitWall, kSplitAt}, {-wh, kSplitWall, kSplitAt}}}}},
                                       false, &meshes.at(5)))) {
            tally->check(false, "the scene made");
            for (SceneMesh& mesh : meshes) {
                release_mesh(gpu, &mesh);
            }
            continue;
        }
        bool split_made = true;
        for (int k = 0; scene.split && k < kSplitLamps; ++k) {
            // (each its own mesh - its own light -, kFittingHalfLength long along z, 15 apart)
            std::vector<Triangle> lamp = fitting_triangles(height, scene.cuts, -30.0 + (15.0 * k));
            for (Triangle& triangle : lamp) {
                for (Vec3& corner : triangle.corners) {
                    corner = {x_of(corner), y_of(corner), kSplitLampsFrom + ((z_of(corner) + kFittingHalfLength) * 0.5)};
                }
            }
            split_made = make_mesh(gpu, lamp, !scene.only_seen, &meshes.at(6 + static_cast<std::size_t>(k))) && split_made;
        }
        tally->check(split_made, "the fittings beyond the wall made");
        // (the fitting's part seen from a point `beside` its near edge's foot: up to this x)
        const auto seen_polygon = [&](double beside) {
            const double most = scene.shaded ? kFittingHalfWidth - (beside * kShade / (1.0 - kShade)) : kFittingHalfWidth;
            const double far_end = scene.split ? kSplitFittingEnd : kFittingHalfLength;
            return std::array<Vec3, 4>{{{-kFittingHalfWidth, height, -kFittingHalfLength},
                                        {most, height, -kFittingHalfLength},
                                        {most, height, far_end},
                                        {-kFittingHalfWidth, height, far_end}}};
        };
        std::vector<uint8_t> counted(static_cast<std::size_t>(kWidth) * kHeight, 0);
        std::vector<NearBand> bands;
        for (std::size_t b = 0; b + 1 < kEdges.size(); ++b) {
            bands.push_back({.from = core::at(kEdges, b), .to = core::at(kEdges, b + 1)});
        }
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                const Vec3 d = pixel_ray(kEyeNear, x + 0.5, y + 0.5);
                if (!(y_of(d) < 0.0)) {
                    continue;
                }
                // (not a pixel that sees the fitting, or the floor through its edge's pixel)
                const Vec3 level = add(kEyeNear, mul(d, (height - y_of(kEyeNear)) / y_of(d)));
                if (std::abs(x_of(level)) <= kFittingHalfWidth + 0.5 && std::abs(z_of(level)) <= kFittingHalfLength + 0.5) {
                    continue;
                }
                const Vec3 at = add(kEyeNear, mul(d, -y_of(kEyeNear) / y_of(d)));
                const double beside = x_of(at) - kFittingHalfWidth;
                if (scene.shaded) {
                    // (not a pixel that sees the shade)
                    const Vec3 plane = add(kEyeNear, mul(d, (kFittingHalfWidth - x_of(kEyeNear)) / x_of(d)));
                    if (y_of(plane) >= shade_foot - 0.5 && y_of(plane) <= height + 0.5 && y_of(plane) > 0.0) {
                        continue;
                    }
                }
                if (std::abs(z_of(at)) > kFittingHalfLength * 0.5 || (scene.split && (z_of(at) < kSplitFrom || z_of(at) > kSplitTo))) {
                    continue;
                }
                if (beside >= kEdges.front() && beside < kEdges.back()) {
                    counted.at((static_cast<std::size_t>(y) * kWidth) + x) = 1;
                }
                for (NearBand& band : bands) {
                    if (beside >= band.from && beside < band.to) {
                        band.pixels.push_back((static_cast<std::size_t>(y) * kWidth) + x);
                        const std::array<Vec3, 4> polygon = seen_polygon(beside);
                        band.exact += x_of(core::at(polygon, 1)) > -kFittingHalfWidth ? polygon_diffuser(at, polygon) * kDiscRadiance : 0.0;
                    }
                }
            }
        }
        // (the split's blocks: those wholly counted)
        std::vector<std::size_t> blocks;
        for (uint32_t y = 0; scene.split && y + kBlock <= kHeight; y += kBlock) {
            for (uint32_t x = 0; x + kBlock <= kWidth; x += kBlock) {
                bool whole = true;
                for (uint32_t k = 0; k < kBlock * kBlock; ++k) {
                    whole = whole && counted.at((static_cast<std::size_t>(y + (k / kBlock)) * kWidth) + x + (k % kBlock)) != 0;
                }
                if (whole) {
                    blocks.push_back((static_cast<std::size_t>(y) * kWidth) + x);
                }
            }
        }
        std::vector<std::vector<double>> block_frames(blocks.size());
        uint64_t lit = 0;
        uint64_t tried = 0;
        std::string sizes;
        for (NearBand& band : bands) {
            band.exact /= static_cast<double>(std::max<std::size_t>(band.pixels.size(), 1));
            sizes += text::format(" %g-%g: %zu px, %.4g;", band.from, band.to, band.pixels.size(), band.exact);
        }
        text::print("  the fitting %.4g units over the surface, %d triangles%s%s%s - bands by the distance from its edge (pixels, the exact light):%s\n",
                    height, 2 * scene.cuts, scene.shaded ? ", a shade at its near edge" : "",
                    scene.hidden ? ", a second fitting wholly hidden behind a wall"
                                 : scene.split ? ", ending 40 units before these pixels, five more beyond a low wall (hidden from them, seen from the floor beyond)" : "",
                    scene.only_seen ? ", those five dark (the bound)" : "",
                    sizes.c_str());
        for (std::size_t m = 0; m < kModes.size(); ++m) {
            const NearMode& mode = core::at(kModes, m);
            if (!every && m != 0 && m + 1 != kModes.size()) {
                continue;
            }
            for (NearBand& band : bands) {
                band.frames.clear();
            }
            for (std::vector<double>& frames : block_frames) {
                frames.clear();
            }
            lit = 0;
            tried = 0;
            RunPlan plan;
            plan.batches = kBatches;
            plan.frames = kFrames;
            plan.settle = 32;
            plan.temporal = mode.temporal;
            plan.spatial = mode.spatial;
            plan.denoiser = mode.denoiser;
            plan.camera = [](int /*frame*/) { return kEyeNear; };
            plan.counted = [](int /*frame*/) { return true; };
            plan.lamps_at = [](int /*frame*/) { return std::vector<rt::Emitter>{}; };
            plan.each_frame = [&](int /*frame*/, const vk::RestirAccumulation& image) {
                for (NearBand& band : bands) {
                    double sum = 0.0;
                    for (const std::size_t i : band.pixels) {
                        sum += i < image.last_light.size() ? static_cast<double>(core::at(image.last_light, i)) : 0.0;
                    }
                    band.frames.push_back(sum / static_cast<double>(std::max<std::size_t>(band.pixels.size(), 1)));
                }
                for (std::size_t b = 0; b < blocks.size(); ++b) {
                    double sum = 0.0;
                    for (uint32_t k = 0; k < kBlock * kBlock; ++k) {
                        const std::size_t i = blocks.at(b) + (static_cast<std::size_t>(k / kBlock) * kWidth) + (k % kBlock);
                        const double v = i < image.last_light.size() ? static_cast<double>(core::at(image.last_light, i)) : 0.0;
                        sum += v;
                        lit += v > 0.0 ? 1U : 0U;
                        ++tried;
                    }
                    block_frames.at(b).push_back(sum / (kBlock * kBlock));
                }
            };
            const std::span<const SceneMesh> everything(meshes);
            const Answer got = restir(gpu, targets, everything, plan, region_of(kEyeNear), &read);
            std::string line;
            double worst = 0.0;
            for (std::size_t b = 0; b < bands.size(); ++b) {
                const NearBand& band = core::at(bands, b);
                const auto n = static_cast<double>(std::max<std::size_t>(band.frames.size(), 1));
                double mean = 0.0;
                for (const double v : band.frames) {
                    mean += v / n;
                }
                double frame_spread = 0.0;
                for (const double v : band.frames) {
                    frame_spread += (v - mean) * (v - mean) / n;
                }
                // (the stretches: kStretch frames' means)
                double stretch_spread = 0.0;
                std::size_t stretches = 0;
                for (std::size_t at = 0; at + kStretch <= band.frames.size(); at += kStretch) {
                    double s = 0.0;
                    for (std::size_t k = 0; k < kStretch; ++k) {
                        s += core::at(band.frames, at + k) / kStretch;
                    }
                    stretch_spread += (s - mean) * (s - mean);
                    ++stretches;
                }
                stretch_spread /= static_cast<double>(std::max<std::size_t>(stretches, 1));
                const double exact = std::max(band.exact, 1e-12);
                // (asserted: every band of an open fitting from a unit's height up; under a shade the three nearest -
                // further out a pixel sees a few percent of the fitting, and the light rays' end margin, a rim of about
                // 0.05 units along the shade's top that isn't shadowed, is +3 % and more of that)
                // (the split: the bands of 150 pixels and more - the two nearest hold 52 and 91 pixels lit in one frame in
                // ten, and their long mean's own error is 2 to 4 %)
                if ((!scene.shaded && !scene.split && height >= 1.0) || (scene.shaded && b < 3) || (scene.split && b >= 2)) {
                    worst = std::max(worst, std::abs(mean - band.exact) / exact);
                }
                line += text::format("  %+6.1f %% (%.1f, %.1f)", 100.0 * (mean - band.exact) / exact,
                                     100.0 * std::sqrt(frame_spread) / exact, 100.0 * std::sqrt(stretch_spread) / exact);
            }
            if (scene.split) {
                // (the pulse: each block's kStretch-frame means' deviation over the block's own long mean, the blocks'
                // mean of it - and the share of the pixels' frames with any light: the light ray reached its light)
                double pulse = 0.0;
                for (const std::vector<double>& frames : block_frames) {
                    double mean = 0.0;
                    for (const double v : frames) {
                        mean += v / static_cast<double>(std::max<std::size_t>(frames.size(), 1));
                    }
                    double spread = 0.0;
                    std::size_t stretches = 0;
                    for (std::size_t at = 0; at + kStretch <= frames.size(); at += kStretch) {
                        double stretch = 0.0;
                        for (std::size_t k = 0; k < kStretch; ++k) {
                            stretch += frames.at(at + k) / kStretch;
                        }
                        spread += (stretch - mean) * (stretch - mean);
                        ++stretches;
                    }
                    pulse += std::sqrt(spread / static_cast<double>(std::max<std::size_t>(stretches, 1))) / std::max(mean, 1e-12);
                }
                line += text::format("  | %zu blocks of %u x %u: lit in %.1f %% of the pixels' frames, a block's %d-frame mean deviates %.1f %%",
                                     blocks.size(), kBlock, kBlock, 100.0 * static_cast<double>(lit) / static_cast<double>(std::max<uint64_t>(tried, 1)),
                                     kStretch, 100.0 * pulse / static_cast<double>(std::max<std::size_t>(blocks.size(), 1)));
            }
            if (scene.shaded || height >= 1.0) {
                tally->check(got.not_finite == 0 && worst <= kNearAgreement,
                             text::format("  %-42s%s (within %.0f %%)", mode.name, line.c_str(), 100.0 * kNearAgreement));
            } else {
                text::print("    %-42s%s%s\n", mode.name, line.c_str(), got.not_finite != 0 ? "  NOT FINITE" : "");
            }
        }
        for (SceneMesh& mesh : meshes) {
            release_mesh(gpu, &mesh);
        }
    }
    text::print("  (each band: the long mean against the exact light; in brackets the band's mean's deviation from frame to "
                "frame and between %d-frame stretches, %% of the exact light)\n", kStretch);
    tally->check(read, "every run read back");
    release_targets(gpu, targets);
}

std::vector<Triangle> sphere_triangles(int slices, int stacks)
{
    const auto corner = [slices, stacks](int i, int j) {
        const double theta = kPi * j / stacks;
        const double phi = 2.0 * kPi * i / slices;
        return add(kSmoothCentre, mul({std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)}, kSmoothRadius));
    };
    std::vector<Triangle> out;
    for (int j = 0; j < stacks; ++j) {
        for (int i = 0; i < slices; ++i) {
            if (j > 0) {
                out.push_back({.corners = {{corner(i, j), corner(i + 1, j), corner(i, j + 1)}}});
            }
            if (j + 1 < stacks) {
                out.push_back({.corners = {{corner(i + 1, j), corner(i + 1, j + 1), corner(i, j + 1)}}});
            }
        }
    }
    return out;
}

// The sphere's mesh: each corner with the sphere's own normal there (`normals` false: none in the mesh - flat-shaded).
bool make_sphere_mesh(render::Gpu& gpu, const std::vector<Triangle>& triangles, bool normals, uint32_t flags, SceneMesh* mesh)
{
    const std::size_t vertices = triangles.size() * 3;
    std::vector<uint8_t> bytes(vertices * kSmoothStride);
    for (std::size_t t = 0; t < triangles.size(); ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::size_t base = ((t * 3) + k) * kSmoothStride;
            const Vec3& corner = core::at(core::at(triangles, t).corners, k);
            const Vec3 normal = unit(sub(corner, kSmoothCentre));
            for (std::size_t axis = 0; axis < 3; ++axis) {
                put_float(bytes, base + (axis * sizeof(float)), static_cast<float>(core::at(corner, axis)));
                put_float(bytes, base + kSmoothNormalAt + (axis * sizeof(float)), static_cast<float>(core::at(normal, axis)));
            }
            put_word(bytes, base + kSmoothColourAt, kGrey);
            put_float(bytes, base + kSmoothUvAt, 0.5F);
            put_float(bytes, base + kSmoothUvAt + sizeof(float), 0.5F);
        }
    }
    void* data = nullptr;
    if (gpu.create_vertex_buffer(static_cast<uint32_t>(bytes.size()), 0, kSmoothFvf, value::kPoolDefault, &mesh->vertices) !=
            value::kResultOk ||
        gpu.lock_vertex_buffer(mesh->vertices, 0, 0, &data, 0) != value::kResultOk) {
        return false;
    }
    std::memcpy(data, bytes.data(), bytes.size());
    if (gpu.unlock_vertex_buffer(mesh->vertices) != value::kResultOk) {
        return false;
    }
    const rt::Geometry geometry{.vertices = mesh->vertices,
                                .vertex_offset = 0,
                                .vertex_stride = kSmoothStride,
                                .vertex_count = static_cast<uint32_t>(vertices),
                                .position_offset = 0,
                                .indices = nullptr,
                                .index_offset = 0,
                                .index_count = 0,
                                .indices_32bit = false,
                                .strip = false,
                                .dynamic = false,
                                .uv_offset = kSmoothUvAt,
                                .uv_format = rt::kUvFloat2,
                                .colour_offset = kSmoothColourAt,
                                .colour_format = rt::kColourA8R8G8B8,
                                .normal_offset = normals ? kSmoothNormalAt : 0U,
                                .normal_format = normals ? rt::kNormalFloat3 : rt::kAttributeNone};
    mesh->id = rt::next_mesh_id();
    rt::ray_tracing()->add_mesh(mesh->id, geometry);
    mesh->material = rt::next_material_id();
    rt::Material surface;
    surface.colour = {1.0F, 1.0F, 1.0F, 1.0F};
    surface.flags = rt::kOpaque;
    surface.filter = value::kFilterPoint;
    rt::ray_tracing()->set_material(mesh->material, surface);
    mesh->flags = flags;
    return true;
}

// The pixels of the view from kEyeA that see a sphere's mesh well inside its outline and have the lamp in front of
// their normal (lit), those of them near the terminator (band) and those in the wedge - the lamp behind their triangle's
// own plane; and the exact light of each lit pixel.
struct SmoothPixels {
    std::vector<uint8_t> lit;
    std::vector<uint8_t> wedge;
    std::vector<uint8_t> band;
    std::vector<double> exact;
    int lit_count = 0;
    int wedge_count = 0;
    int band_count = 0;
};
SmoothPixels smooth_pixels(const std::vector<Triangle>& triangles, const std::vector<rt::Emitter>& lamps)
{
    SmoothPixels out;
    const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
    out.lit.assign(pixels, 0);
    out.wedge.assign(pixels, 0);
    out.band.assign(pixels, 0);
    out.exact.assign(pixels, 0.0);
    for (uint32_t y = 0; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            const Vec3 d = pixel_ray(kEyeA, x + 0.5, y + 0.5);
            double nearest = 1.0e30;
            Vec3 face{};
            for (const Triangle& t : triangles) {
                const Vec3& a = core::at(t.corners, 0);
                const Vec3 e1 = sub(core::at(t.corners, 1), a);
                const Vec3 e2 = sub(core::at(t.corners, 2), a);
                const Vec3 h = cross(d, e2);
                const double det = dot(e1, h);
                if (std::abs(det) < 1e-12) {
                    continue;
                }
                const Vec3 s = sub(kEyeA, a);
                const double u = dot(s, h) / det;
                const Vec3 q = cross(s, e1);
                const double v = dot(d, q) / det;
                const double distance = dot(e2, q) / det;
                if (u < 0.0 || v < 0.0 || u + v > 1.0 || distance <= 0.0 || distance >= nearest) {
                    continue;
                }
                nearest = distance;
                face = unit(cross(e1, e2));
            }
            if (nearest > 1.0e29) {
                continue;
            }
            const Vec3 p = add(kEyeA, mul(d, nearest));
            const Vec3 n = unit(sub(p, kSmoothCentre)); // (the corners' normals blended: the sphere's own toward the point)
            if (dot(face, n) < 0.0) {
                face = mul(face, -1.0);
            }
            const Vec3 l = unit(sub(kSmoothLamp, p));
            constexpr double kInside = 0.35; // (the view's cosine with the normal: off the outline)
            constexpr double kLit = 0.05;    // (the lamp's whole ball over the normal's horizon)
            constexpr double kBand = 0.3;
            if (dot(n, mul(d, -1.0)) < kInside || dot(n, l) < kLit) {
                continue;
            }
            const std::size_t i = (static_cast<std::size_t>(y) * kWidth) + x;
            core::at(out.lit, i) = 1;
            core::at(out.exact, i) = exact_light(kEyeA, p, n, lamps);
            ++out.lit_count;
            if (dot(n, l) < kBand) {
                core::at(out.band, i) = 1;
                ++out.band_count;
            }
            if (dot(face, l) <= 0.0) {
                core::at(out.wedge, i) = 1;
                ++out.wedge_count;
            }
        }
    }
    return out;
}

void check_smooth_mesh(render::Gpu& gpu, Tally* tally)
{
    text::print("a smooth mesh's terminator (a 12 x 8 sphere with its normals, a lamp level with it across the view):\n");
    const std::vector<Triangle> coarse = sphere_triangles(12, 8);
    const std::vector<Triangle> fine = sphere_triangles(48, 32);
    Targets targets;
    SceneMesh floor;
    SceneMesh world;    // the coarse sphere, a world mesh with its normals
    SceneMesh object;   // ... an object
    SceneMesh faceted;  // ... a world mesh without normals
    SceneMesh many;     // the fine sphere
    const bool made = make_targets(gpu, &targets) && make_mesh(gpu, floor_triangles(), false, &floor) &&
                      make_sphere_mesh(gpu, coarse, true, kWorldOpaque, &world) &&
                      make_sphere_mesh(gpu, coarse, true, rt::kObject | rt::kOpaque | rt::kCastsShadow, &object) &&
                      make_sphere_mesh(gpu, coarse, false, kWorldOpaque, &faceted) &&
                      make_sphere_mesh(gpu, fine, true, kWorldOpaque, &many);
    tally->check(made, "the scene made (a floor; the sphere as a world mesh, as an object, without normals; a fine one)");
    if (made) {
        const std::vector<rt::Emitter> lamps{lamp_at(kSmoothLamp, 20.0F, 30.0F)};
        const SmoothPixels where = smooth_pixels(coarse, lamps);
        const SmoothPixels where_fine = smooth_pixels(fine, lamps);
        tally->check(where.lit_count > 400 && where.wedge_count > 20 && where.band_count > 100,
                     text::format("the sphere seen: %d lit pixels off its outline, %d near the terminator, %d in the wedge "
                                  "(the lamp behind their triangle's plane, in front of their shading normal); the fine "
                                  "one's wedge %d",
                                  where.lit_count, where.band_count, where.wedge_count, where_fine.wedge_count));
        bool read = true;
        const auto with = [&floor](const SceneMesh& sphere) { return std::array<SceneMesh, 2>{floor, sphere}; };
        const auto reference_of = [&](const SceneMesh& sphere) {
            const std::array<SceneMesh, 2> meshes = with(sphere);
            return reference(gpu, targets, meshes, kEyeA, lamps, &read);
        };
        const auto restir_of = [&](const SceneMesh& sphere) {
            const std::array<SceneMesh, 2> meshes = with(sphere);
            RunPlan plan;
            plan.camera = [](int /*frame*/) { return kEyeA; };
            plan.counted = [](int /*frame*/) { return true; };
            plan.lamps_at = [&lamps](int /*frame*/) { return lamps; };
            return restir(gpu, targets, meshes, plan, where.lit, &read);
        };
        const Answer ref_many = reference_of(many);
        const Answer ref_world = reference_of(world);
        const Answer ref_faceted = reference_of(faceted);
        const Answer di_world = restir_of(world);
        const Answer di_object = restir_of(object);
        const auto pixel = [](const Answer& a, std::size_t i) {
            const std::array<float, 3>& c = core::at(a.pixels, i);
            return luma({core::at(c, 0), core::at(c, 1), core::at(c, 2)});
        };
        // an image's light over a region as a share of the exact light there, less one
        const auto off = [&pixel](const Answer& a, const SmoothPixels& from, const std::vector<uint8_t>& region) {
            double got = 0.0;
            double want = 0.0;
            for (std::size_t i = 0; i < region.size() && i < a.pixels.size(); ++i) {
                if (core::at(region, i) != 0) {
                    got += pixel(a, i);
                    want += core::at(from.exact, i);
                }
            }
            return want > 0.0 ? (got / want) - 1.0 : -1.0;
        };
        double lit_mean = 0.0;
        for (std::size_t i = 0; i < where.exact.size(); ++i) {
            lit_mean += core::at(where.exact, i) / std::max(where.lit_count, 1);
        }
        // the largest step between two lit pixels side by side that the exact light doesn't have, in the lit mean
        const auto step = [&](const Answer& a) {
            double worst = 0.0;
            for (uint32_t y = 0; y < kHeight; ++y) {
                for (uint32_t x = 0; x + 1 < kWidth; ++x) {
                    const std::size_t i = (static_cast<std::size_t>(y) * kWidth) + x;
                    if (core::at(where.lit, i) == 0 || core::at(where.lit, i + 1) == 0 || i + 1 >= a.pixels.size()) {
                        continue;
                    }
                    const double got = pixel(a, i + 1) - pixel(a, i);
                    const double want = core::at(where.exact, i + 1) - core::at(where.exact, i);
                    worst = std::max(worst, std::abs(got - want));
                }
            }
            return worst / std::max(lit_mean, 1e-12);
        };
        text::print("  against the exact light of the normals' surface   lit      terminator   wedge    largest step / the lit mean\n");
        text::print("    %-46s %+7.2f %%  %+7.2f %%  %+7.2f %%\n", "the fine sphere, the reference",
                    100.0 * off(ref_many, where_fine, where_fine.lit), 100.0 * off(ref_many, where_fine, where_fine.band),
                    100.0 * off(ref_many, where_fine, where_fine.wedge));
        const auto row = [&](const char* name, const Answer& a) {
            text::print("    %-46s %+7.2f %%  %+7.2f %%  %+7.2f %%  %.4f\n", name, 100.0 * off(a, where, where.lit),
                        100.0 * off(a, where, where.band), 100.0 * off(a, where, where.wedge), step(a));
        };
        row("the coarse sphere, the reference", ref_world);
        row("... without normals, the reference", ref_faceted);
        row("... ReSTIR DI, a world mesh", di_world);
        row("... ReSTIR DI, an object", di_object);
        const auto within = [&](const Answer& a, double lit, double band, double wedge) {
            return std::abs(off(a, where, where.lit)) <= lit && std::abs(off(a, where, where.band)) <= band &&
                   std::abs(off(a, where, where.wedge)) <= wedge;
        };
        tally->check(read && lit_mean > 0.0, "the runs read back");
        tally->check(std::abs(off(ref_many, where_fine, where_fine.lit)) <= 0.02 &&
                         std::abs(off(ref_many, where_fine, where_fine.band)) <= 0.03,
                     "a sphere of many triangles gets the exact light of its normals' surface (the reference: lit within "
                     "2 %, near the terminator 3 %)");
        tally->check(within(ref_world, 0.02, 0.03, 0.05),
                     "the reference: the coarse sphere gets it too (lit within 2 %, near the terminator 3 %, the wedge "
                     "5 % - cut at the triangle's plane the wedge's pixels had none)");
        tally->check(within(di_world, 0.03, 0.04, 0.08),
                     "ReSTIR DI, the sphere a world mesh (its own triangles in its rays' way): the same (3 %, 4 %, 8 %)");
        tally->check(within(di_object, 0.03, 0.04, 0.08), "ReSTIR DI, the sphere an object: the same");
        tally->check(step(ref_world) < 0.25 * step(ref_faceted) && step(di_world) < 0.25 * step(ref_faceted),
                     text::format("no step at a triangle's edge the exact light doesn't have: the largest %.4f of the lit "
                                  "mean (ReSTIR DI %.4f), the flat-shaded sphere's %.4f (the measure sees triangles)",
                                  step(ref_world), step(di_world), step(ref_faceted)));
        tally->check(ref_many.not_finite + ref_world.not_finite + di_world.not_finite + di_object.not_finite == 0,
                     "every pixel finite");
    }
    for (SceneMesh* mesh : {&floor, &world, &object, &faceted, &many}) {
        release_mesh(gpu, mesh);
    }
    release_targets(gpu, targets);
}

int run(const Options& options, SDL_Window* window)
{
    Tally tally;
    const Opened opened = open_device(options, window);
    if (opened == Opened::kNoRayQueries) {
        return 2;
    }
    if (opened == Opened::kNoDevice) {
        return vk::loader_version() == 0 ? 2 : 1;
    }
    if (options.only == "near") {
        check_near_fitting(vk::gpu(), &tally, true);
    } else {
        check_device(vk::gpu(), &tally);
        check_photometry(vk::gpu(), &tally);
        check_near_fitting(vk::gpu(), &tally, false);
        check_smooth_mesh(vk::gpu(), &tally);
    }
    vk::set_path_overrides({});
    vk::set_restir_overrides({});
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::finish_work(state);
    }
    vk::gpu_context().shutdown();
    tally.check(validation_messages() == 0, text::format("validation messages: %d", validation_messages()));
    text::print("%d checks passed, %d failed\n", tally.passed, tally.failed);
    return tally.failed == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    set_log_listener(print_log_line);
    const Options options = read_options(std::span(argv, static_cast<size_t>(argc)));
    text::print("thug2_vulkan_restir_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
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
    SDL_Window* window = SDL_CreateWindow("thug2 Vulkan ReSTIR check", kWindowWidth, kWindowHeight,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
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
