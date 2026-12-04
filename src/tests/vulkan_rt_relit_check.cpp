// NOT ORIGINAL - thug2_vulkan_rt_relit_check.exe: the relit mode's analysis (engine/gfx/rt_relit.h, [Graphics] rt_relit)
// tried on this machine against a level whose bake is known.
//
// The level: a ground of 24 x 24 quads, a building and a pillar standing on it (their faces' own vertices, each mesh
// a vertex buffer and an index buffer made through render::Gpu, registered with the Vulkan RayTracing as render_pc's
// frame record registers the world's), a degenerate triangle and an unused vertex among them. Every vertex has a known
// tint (the ground's with a red-painted square, the building's, the pillar's) and the "bake" is made here on the
// processor: a ray tracer of the processor's own (render::rt::RayTracing over the same triangles, double precision)
// runs the analysis's own tracing (trace_relit_light: the same rays) for the level's sun, and the baked colour is
// tint x (a S + b K + g B) - a lamp's light added round a point in the building's shadow - rounded to bytes as the
// game's are (128: 1). The bounce B reads the baked colours themselves, so the bake is iterated until it holds still.
// Then the analysis runs as the game runs it, its rays through the Vulkan RayTracing (ray queries), and:
//   - its traced light (the sun's and the sky's shares, the bounce) is the processor's for the same rays;
//   - each channel's sky and bounce against its sun are the bake's, and the tints (up to the factor per channel the
//     colours can't tell from the light) the known ones, the red square told from the ground round it;
//   - the lamp's light comes back as the residual where it was added (its pool's middle in full, most of it overall),
//     and next to none elsewhere;
//   - relit at the bake's own sun (strength 1, detail 1, the residual kept) the colours are the bake's within a byte;
//     strength 0 gives the bake exactly;
//   - relit by another sun (the sun's rays traced again on the device) the colours are those of a bake made here for
//     that sun with the same tints and lamp;
//   - the game's own guard: rt_sun.h's fit finds the bake's sun in the level, and none in a level whose bake has no sun
//     (a, the sun's light, 0: indoors - it keeps its bake);
//   - (round U0 COLOUR) a white lamp's light a black body's: solved ones at their measured temperature, an untold glow at
//     its kind's as the level's solved lamps measured it (not its card's drawn colour), a point light and a sign their own;
//   - no value is NaN or infinite; the per-level JSON reads as the game reads it; no validation message.
//   thug2_vulkan_rt_relit_check [--device N] [--display N] [--no-validation] [--perf]
//   thug2_vulkan_rt_relit_check --lamps <file.relit> [--near x,y,z]   (round U0) a level's lamps by colour, no device
// Exit code: 0 when every check passed, 1 when one failed, 2 when this machine has no Vulkan ray tracing for it.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <ratio>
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
#include "engine/gfx/lamp_fixtures.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/relit_data.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_light_list.h"
#include "engine/gfx/rt_relit.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sun.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

namespace value = render::gpu_value;
namespace rt = render::rt;
using rt::Rgbf;
using rt::Vec3;

// (round L - the light store holds physical light, engine/gfx/light_store.h) The bake's colour as the decomposition
// explains it: the tint the fit found x the vertex's light (rt::relit_received) + its emission, display-referred, 128 the
// game's white, held to a byte - the old colour word's form, what the checks compare with the bake's bytes. (Round
// MATALB: the game draws the material's albedo x the light - the tint is no albedo -, but what these cases check is the
// decomposition itself: that it tells the bake's light from its colours.)
uint32_t drawn_colour(const rt::RelitModel& model, const rt::RelitVertex& vertex, const rt::RelitLighting& lighting)
{
    const Rgbf received = rt::relit_received(model, vertex, lighting);
    uint32_t out = 0xFF000000U;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float light = (core::at(vertex.tint, ch) * core::at(received, ch)) + std::max(core::at(vertex.emit, ch), 0.0F);
        const float value = std::clamp(rt::display_from_linear(light), 0.0F, 255.0F / 128.0F) * 128.0F;
        const auto byte = static_cast<uint32_t>(std::lround(std::min(value, 255.0F)));
        out |= byte << (ch == 0 ? 16U : ch == 1 ? 8U : 0U);
    }
    return out;
}

constexpr int kWindowWidth = 320;
constexpr int kWindowHeight = 240;
constexpr int kBitsPerByte = 8;
constexpr uint32_t kFvf = 0x042; // XYZ | DIFFUSE
constexpr uint32_t kStride = 16; // the position, the colour at 12
constexpr uint32_t kColourOffset = 12;
constexpr uint32_t kFormatIndex32 = 102; // D3DFMT_INDEX32
constexpr double kEpsilon = 1e-9;
constexpr int kBakeRounds = 8; // the bake iterated this often (its bounce reads its own colours)
constexpr float kBytes = 128.0F;
constexpr float kMaxByte = 255.0F;
constexpr int kRedShift = 16;
constexpr int kGreenShift = 8;
constexpr uint32_t kOpaqueAlpha = 0xFF000000U;
constexpr uint32_t kByteMask = 0xFF;
constexpr rt::MeshId kCpuIds = 0x7F000000U; // (the processor's meshes' ids: never the device's)
constexpr float kLumaRed = 0.299F;
constexpr float kLumaGreen = 0.587F;
constexpr float kLumaBlue = 0.114F;
constexpr float kTiny = 1e-6F;
constexpr double kTinyDouble = 1e-9;

// The level: a ground of kGroundQuads x kGroundQuads quads, a building and a pillar (sunk into the ground, so that no
// ray starts on its plane), an unused vertex under the ground.
constexpr uint32_t kGroundQuads = 24;
constexpr float kGroundHalf = 1200.0F;
constexpr uint32_t kWallSteps = 6; // a face's quads a side
constexpr Vec3 kUnusedVertex{0.0F, -50.0F, 0.0F};
constexpr Vec3 kBuildingLow{-450.0F, -40.0F, -450.0F};
constexpr Vec3 kBuildingSize{400.0F, 360.0F, 360.0F};
constexpr Vec3 kPillarLow{350.0F, -40.0F, -150.0F};
constexpr Vec3 kPillarSize{90.0F, 460.0F, 90.0F};
constexpr std::size_t kGround = 0; // (the meshes' places)
constexpr std::size_t kBuilding = 1;
constexpr std::size_t kPillar = 2;
// The tints: the ground's (a red-painted square of it, x and z from - to), the building's, the pillar's.
constexpr Rgbf kGroundTint{0.90F, 0.86F, 0.76F};
constexpr Rgbf kRedTint{1.30F, 0.62F, 0.50F};
constexpr std::array<float, 2> kRedSquare{200.0F, 700.0F};
constexpr Rgbf kBuildingTint{0.82F, 0.80F, 0.92F};
constexpr Rgbf kPillarTint{0.62F, 0.62F, 0.60F};

// The bake's light: the sun's colour (a), the sky's (b), the bounce's weight (g); the sun and the moved sun; the lamp -
// in the building's shadow (the building's top throws it about 250 x and 200 z away from the sun), its light falling
// off to nothing at kLampRadius.
constexpr Rgbf kSunLight{1.00F, 0.95F, 0.85F};
constexpr Rgbf kSkyLight{0.35F, 0.40F, 0.50F};
// (lighting round A2: the bounce is radiance in the light's own unit - its coefficient 1, physically; the fit's g only
// describes a bake)
constexpr Rgbf kBounceWeight{1.0F, 1.0F, 1.0F};
constexpr Vec3 kSunToward{0.55F, 0.70F, 0.45F};
constexpr Vec3 kMovedSun{-0.60F, 0.55F, 0.20F};
constexpr Rgbf kLampLight{0.70F, 0.55F, 0.30F};
constexpr Vec3 kLampAt{-600.0F, 0.0F, -550.0F};
constexpr float kLampRadius = 400.0F;

// What the checks allow.
constexpr float kLampShadedLeast = 0.2F;       // a ground vertex lit this much (luma) by the lamp in the shadow ...
constexpr std::size_t kLampShadedVertices = 4; // ... this many of them, at least
constexpr uint64_t kWarmFrames = 3;            // frames before tracing (the BLASes built and compacted)
constexpr float kOnPlane = 1e-3F;
constexpr float kSameShare = 1e-4F; // a sun's / sky's share the same
constexpr float kBounceSlack = 0.02F;
constexpr double kTracedShare = 0.99;     // of the vertices with the processor's light
constexpr float kSkySlack = 0.08F;        // the sky over the sun, relative
constexpr float kBounceRatioSlack = 0.2F; // the bounce over the sun, relative
constexpr float kTintSlack = 0.06F;       // a tint, relative ...
constexpr float kTintFloor = 0.02F;       // ... and absolute
constexpr double kTintsShare = 0.95;
constexpr float kContrastSlack = 0.15F;
constexpr float kLampSome = 0.25F;        // the lamp at least this share of the bake: its light counted
constexpr float kLampMiddle = 0.4F;       // the pool's middle (the lamp's luma above this) ...
constexpr float kLampMiddleSlack = 0.15F; // ... back within this share
constexpr double kLampEnergy = 0.4;       // of the counted lamp light back as the residual, at least
constexpr double kResidualElsewhere = 0.01;
constexpr double kWithinByteShare = 0.97; // relit at the bake's sun: within a byte
constexpr float kRelitPerByteLight = 1.0F / 128.0F; // (a byte of light: 128 is 1)
constexpr int kMovedBytes = 4;            // relit by the moved sun: within this many bytes ...
constexpr double kMovedShare = 0.95;      // ... at this share of the vertices
constexpr int kChangedBytes = 8;          // the moved sun's bake changed more than this ...
constexpr std::size_t kChangedPart = 10;  // ... at more than one vertex in this many
constexpr float kUpFacing = 0.7F;         // the baked sun's samples: triangles this much up (rt_sun.h)
constexpr float kSunFoundDegrees = 15.0F; // the bake's sun found within this of the one it was made with
constexpr float kDegreesPerRadian = 57.29578F;
constexpr float kThird = 1.0F / 3.0F;

// --perf: a level of the game's size.
constexpr uint32_t kPerfTiles = 12;
constexpr float kPerfTile = 2000.0F;
constexpr uint32_t kPerfTileQuads = 40;
constexpr uint32_t kGrey = 0xFF808080U;
constexpr uint64_t kPerfFrames = 40; // (after the asked traces' frames)
constexpr uint64_t kAskedFrame = kWarmFrames + 1; // (the asked trace's frames: up to kPerfFrames)
constexpr uint64_t kAfterPerfFrame = 50;
constexpr uint64_t kLastFrame = 60;

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
    bool perf = false;
    std::string lamps; // (round U0) --lamps <file.relit>: its lamps' colours listed, no device
    std::array<float, 3> point{};
    bool has_point = false;
};

Options read_options(std::span<char*> arguments)
{
    Options options;
    for (size_t iv = 1; iv < arguments.size(); ++iv) {
        const std::string_view argument = core::at(arguments, iv);
        const bool has_value = iv + 1 < arguments.size();
        if (argument == "--no-validation") {
            options.validation = false;
        } else if (argument == "--perf") {
            options.perf = true;
        } else if (argument == "--lamps" && has_value) {
            options.lamps = core::at(arguments, ++iv);
        } else if (argument == "--near" && has_value) {
            const std::string_view at = core::at(arguments, ++iv);
            std::size_t from = 0;
            for (std::size_t k = 0; k < 3; ++k) {
                const std::size_t comma = std::min(at.find(',', from), at.size());
                core::at(options.point, k) = static_cast<float>(text::to_double(std::string(at.substr(from, comma - from)).c_str()));
                from = comma + 1;
            }
            options.has_point = true;
        } else if (argument == "--device" && has_value) {
            options.device = text::to_int(core::at(arguments, ++iv));
        } else if (argument == "--display" && has_value) {
            options.display = text::to_int(core::at(arguments, ++iv));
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

float luma(const Rgbf& colour)
{
    return (kLumaRed * std::get<0>(colour)) + (kLumaGreen * std::get<1>(colour)) + (kLumaBlue * std::get<2>(colour));
}

Rgbf times_rgb(const Rgbf& one, const Rgbf& other)
{
    return {std::get<0>(one) * std::get<0>(other), std::get<1>(one) * std::get<1>(other),
            std::get<2>(one) * std::get<2>(other)};
}

Vec3 unit(const Vec3& vi)
{
    const float length = std::sqrt(rt::dot(vi, vi));
    return rt::scaled(vi, 1.0F / length);
}

uint32_t to_argb(const Rgbf& light)
{
    std::array<uint32_t, 3> bytes{};
    for (std::size_t ch = 0; ch < bytes.size(); ++ch) {
        core::at(bytes, ch) =
            static_cast<uint32_t>(std::lround(std::clamp(rt::display_from_linear(core::at(light, ch)) * kBytes, 0.0F, kMaxByte)));
    }
    return kOpaqueAlpha | (core::at(bytes, 0) << kRedShift) | (core::at(bytes, 1) << kGreenShift) | core::at(bytes, 2);
}

// --- the level -------------------------------------------------------------------------------------------------------

struct Level {
    std::vector<rt::RelitMesh> meshes;
    std::vector<std::vector<Rgbf>> tints; // the known ones
    std::vector<std::vector<Rgbf>> lamps; // the lamp's light added at each vertex
};

// A quad's vertices (counterclockwise seen from its front, so (b - a) x (c - a) points out) as `steps` x `steps`
// quads, added to `mesh`.
struct Face {
    Vec3 corner{};
    Vec3 across{};
    Vec3 up{};
};
void add_face(rt::RelitMesh* mesh, const Face& face, uint32_t steps)
{
    const auto first = static_cast<uint32_t>(mesh->positions.size());
    for (uint32_t row = 0; row <= steps; ++row) {
        for (uint32_t column = 0; column <= steps; ++column) {
            const float u = static_cast<float>(column) / static_cast<float>(steps);
            const float v = static_cast<float>(row) / static_cast<float>(steps);
            mesh->positions.push_back(
                rt::plus(face.corner, rt::plus(rt::scaled(face.across, u), rt::scaled(face.up, v))));
        }
    }
    const uint32_t stride = steps + 1;
    for (uint32_t row = 0; row < steps; ++row) {
        for (uint32_t column = 0; column < steps; ++column) {
            const uint32_t corner = first + (row * stride) + column;
            mesh->triangles.push_back({corner, corner + 1, corner + stride + 1});
            mesh->triangles.push_back({corner, corner + stride + 1, corner + stride});
        }
    }
}

// A box standing on the ground: four walls and a roof, each face its own vertices (counterclockwise from outside:
// across x up points out).
rt::RelitMesh box(const Vec3& low, const Vec3& size)
{
    rt::RelitMesh mesh;
    const auto [x, y, z] = low;
    const auto [width, height, depth] = size;
    add_face(&mesh, {.corner = {x, y, z}, .across = {0, 0, depth}, .up = {0, height, 0}}, kWallSteps); // -x
    add_face(&mesh, {.corner = {x + width, y, z + depth}, .across = {0, 0, -depth}, .up = {0, height, 0}},
             kWallSteps);                                                                                       // +x
    add_face(&mesh, {.corner = {x + width, y, z}, .across = {-width, 0, 0}, .up = {0, height, 0}}, kWallSteps); // -z
    add_face(&mesh, {.corner = {x, y, z + depth}, .across = {width, 0, 0}, .up = {0, height, 0}}, kWallSteps);  // +z
    add_face(&mesh, {.corner = {x, y + height, z}, .across = {0, 0, depth}, .up = {width, 0, 0}}, kWallSteps);  // roof
    return mesh;
}

bool in_red_square(const Vec3& point)
{
    const auto [low, high] = kRedSquare;
    return rt::x_of(point) > low && rt::x_of(point) < high && rt::z_of(point) > low && rt::z_of(point) < high;
}

Level make_level()
{
    Level level;
    rt::RelitMesh ground;
    add_face(
        &ground,
        {.corner = {-kGroundHalf, 0, -kGroundHalf}, .across = {0, 0, 2 * kGroundHalf}, .up = {2 * kGroundHalf, 0, 0}},
        kGroundQuads);
    // (a degenerate triangle and an unused vertex: nothing may break on them)
    ground.triangles.push_back({0, 0, 1});
    ground.positions.push_back(kUnusedVertex);
    level.meshes.push_back(std::move(ground));
    level.meshes.push_back(box(kBuildingLow, kBuildingSize));
    level.meshes.push_back(box(kPillarLow, kPillarSize));
    for (std::size_t index = 0; index < level.meshes.size(); ++index) {
        std::vector<Rgbf> tints;
        std::vector<Rgbf> lamps;
        for (const Vec3& point : core::at(level.meshes, index).positions) {
            Rgbf tint = kGroundTint;
            if (index == kBuilding) {
                tint = kBuildingTint;
            } else if (index == kPillar) {
                tint = kPillarTint;
            } else if (in_red_square(point)) {
                tint = kRedTint;
            }
            tints.push_back(tint);
            const Vec3 off = rt::minus(point, kLampAt);
            const float fall = std::max(0.0F, 1.0F - (std::sqrt(rt::dot(off, off)) / kLampRadius));
            lamps.push_back(rt::scaled(kLampLight, fall * fall));
        }
        level.tints.push_back(std::move(tints));
        level.lamps.push_back(std::move(lamps));
    }
    return level;
}

// --- a ray tracer on the processor -------------------------------------------------------------------------------------

using Double3 = std::array<double, 3>;
Double3 widened(const Vec3& v) { return {rt::x_of(v), rt::y_of(v), rt::z_of(v)}; }
Double3 minus(const Double3& a, const Double3& b)
{
    return {std::get<0>(a) - std::get<0>(b), std::get<1>(a) - std::get<1>(b), std::get<2>(a) - std::get<2>(b)};
}
double dot(const Double3& a, const Double3& b)
{
    return (std::get<0>(a) * std::get<0>(b)) + (std::get<1>(a) * std::get<1>(b)) + (std::get<2>(a) * std::get<2>(b));
}
Double3 cross(const Double3& a, const Double3& b)
{
    return {(std::get<1>(a) * std::get<2>(b)) - (std::get<2>(a) * std::get<1>(b)),
            (std::get<2>(a) * std::get<0>(b)) - (std::get<0>(a) * std::get<2>(b)),
            (std::get<0>(a) * std::get<1>(b)) - (std::get<1>(a) * std::get<0>(b))};
}

// A ray against a triangle (Moller-Trumbore, double precision): its distance, or a negative value for a miss.
struct Ray {
    Double3 origin{};
    Double3 direction{};
};
double hit_distance(const std::array<Double3, 3>& corners, const Ray& ray)
{
    const Double3& origin = ray.origin;
    const Double3& direction = ray.direction;
    constexpr double kMiss = -1.0;
    const auto& [first, second, third] = corners;
    const Double3 edge1 = minus(second, first);
    const Double3 edge2 = minus(third, first);
    const Double3 across = cross(direction, edge2);
    const double det = dot(edge1, across);
    if (std::abs(det) < kEpsilon) {
        return kMiss;
    }
    const double inverse = 1.0 / det;
    const Double3 from = minus(origin, first);
    const double u = dot(from, across) * inverse;
    if (u < 0.0 || u > 1.0) {
        return kMiss;
    }
    const Double3 up = cross(from, edge1);
    const double v = dot(direction, up) * inverse;
    if (v < 0.0 || u + v > 1.0) {
        return kMiss;
    }
    return dot(edge2, up) * inverse;
}

class CpuTracer final : public rt::RayTracing {
public:
    explicit CpuTracer(std::span<const rt::RelitMesh> meshes, float albedo = 1.0F) : meshes_(meshes), albedo_(albedo) {}
    [[nodiscard]] bool available() const override { return true; }
    void add_mesh(rt::MeshId mesh, const rt::Geometry& geometry) override { (void)mesh, (void)geometry; }
    void remove_mesh(rt::MeshId mesh) override { (void)mesh; }
    void mesh_changed(rt::MeshId mesh) override { (void)mesh; }
    void begin_frame(const rt::FrameRecord& record) override { (void)record; }
    void probe_many(std::span<const rt::ProbeRequest> rays, std::vector<rt::ProbeResult>* results) override
    {
        results->assign(rays.size(), rt::ProbeResult{});
        for (std::size_t index = 0; index < rays.size(); ++index) {
            core::at(*results, index) = trace(core::at(rays, index));
        }
    }

private:
    [[nodiscard]] rt::ProbeResult trace(const rt::ProbeRequest& ray) const
    {
        rt::ProbeResult out{.traced = true};
        if (ray.albedo) {
            out.albedo = {albedo_, albedo_, albedo_}; // (round MATALB: every surface's material albedo the tracer's)
        }
        const Double3 origin = widened(ray.origin);
        const Double3 direction = widened(unit(ray.direction));
        double best = ray.max_distance;
        for (std::size_t mesh_index = 0; mesh_index < meshes_.size(); ++mesh_index) {
            const rt::RelitMesh& mesh = core::at(meshes_, mesh_index);
            for (std::size_t triangle = 0; triangle < mesh.triangles.size(); ++triangle) {
                const auto [one, two, three] = core::at(mesh.triangles, triangle);
                const double distance =
                    hit_distance({widened(core::at(mesh.positions, one)), widened(core::at(mesh.positions, two)),
                                  widened(core::at(mesh.positions, three))},
                                 {.origin = origin, .direction = direction});
                if (distance > 0.0 && distance < best) {
                    best = distance;
                    out.hit = true;
                    out.distance = static_cast<float>(distance);
                    out.instance = static_cast<uint32_t>(mesh_index);
                    out.mesh = mesh.id;
                    out.primitive = static_cast<uint32_t>(triangle);
                }
            }
        }
        return out;
    }

    std::span<const rt::RelitMesh> meshes_;
    float albedo_ = 1.0F;
};

// The bake made on the processor: colours = tint x (a S + b K + g B) + lamp, iterated (B reads the colours). The
// sun's light (a) zero: a level without a sun.
struct BakeSun {
    Vec3 toward{};
    Rgbf light{};
    Rgbf sky = kSkyLight; // (added by the time of day: a dimmer sky's)
};
// (lighting round A2) The lighting a model's own light gives - its sun and sky (x the scales) toward `toward`: what the
// game's lighting state gives in the global unit (rt_relit.h RelitLighting).
rt::RelitLighting lit_by(const rt::RelitModel& model, const Vec3& toward, float sun_scale = 1.0F, float sky_scale = 1.0F,
                         float lamps = 0.0F)
{
    return {.toward = toward,
            .sun = model.sunless ? Rgbf{} : rt::scaled(model.sun, sun_scale),
            .sky = rt::scaled(model.sky, sky_scale),
            .lamps = lamps};
}

std::vector<rt::RelitVertices> bake(Level* level, const BakeSun& sun, const rt::RelitParams& params)
{
    // (start from the tints alone; ids of the processor's own, so its hits find their meshes)
    for (std::size_t index = 0; index < level->meshes.size(); ++index) {
        rt::RelitMesh& mesh = core::at(level->meshes, index);
        mesh.id = kCpuIds + static_cast<rt::MeshId>(index);
        mesh.colours.resize(mesh.positions.size());
        for (std::size_t vertex = 0; vertex < mesh.positions.size(); ++vertex) {
            core::at(mesh.colours, vertex) = to_argb(core::at(core::at(level->tints, index), vertex));
        }
    }
    CpuTracer cpu(level->meshes);
    std::vector<rt::RelitVertices> light;
    rt::RelitStats stats;
    rt::RelitModel truth;
    truth.valid = true;
    truth.toward = unit(sun.toward);
    truth.sun = sun.light;
    truth.sky = sun.sky;
    truth.bounce = kBounceWeight;
    for (int round = 0; round < kBakeRounds; ++round) {
        // (the bounce again from the colours now: the hits are the same, only what they bring changes)
        rt::trace_relit_light(level->meshes, {}, sun.toward, params, cpu, &light, &stats);
        for (std::size_t index = 0; index < level->meshes.size(); ++index) {
            rt::RelitMesh& mesh = core::at(level->meshes, index);
            for (std::size_t vertex = 0; vertex < mesh.positions.size(); ++vertex) {
                const Rgbf lit =
                    rt::relit_light(truth, core::at(core::at(light, index), vertex), lit_by(truth, truth.toward));
                const Rgbf& tint = core::at(core::at(level->tints, index), vertex);
                const Rgbf& lamp = core::at(core::at(level->lamps, index), vertex);
                Rgbf baked{};
                for (std::size_t channel = 0; channel < baked.size(); ++channel) {
                    core::at(baked, channel) =
                        (core::at(tint, channel) * core::at(lit, channel)) + core::at(lamp, channel);
                }
                core::at(mesh.colours, vertex) = to_argb(baked);
            }
        }
    }
    return light;
}

// --- the device's meshes -----------------------------------------------------------------------------------------------

struct DeviceMesh {
    render::GpuVertexBuffer* vertices = nullptr;
    render::GpuIndexBuffer* indices = nullptr;
    rt::MeshId id = 0;
};

bool make_device_mesh(render::Gpu& gpu, rt::RelitMesh* mesh, DeviceMesh* out)
{
    std::vector<uint8_t> bytes(mesh->positions.size() * kStride);
    for (std::size_t vi = 0; vi < mesh->positions.size(); ++vi) {
        std::memcpy(&core::at(bytes, vi * kStride), core::at(mesh->positions, vi).data(), sizeof(Vec3));
        const uint32_t colour = mesh->colours.empty() ? kOpaqueAlpha : core::at(mesh->colours, vi);
        std::memcpy(&core::at(bytes, (vi * kStride) + kColourOffset), &colour, sizeof(colour));
    }
    std::vector<uint32_t> indices;
    for (const auto& [pa, pb, ch] : mesh->triangles) {
        indices.insert(indices.end(), {pa, pb, ch});
    }
    void* data = nullptr;
    if (gpu.create_vertex_buffer(static_cast<uint32_t>(bytes.size()), 0, kFvf, value::kPoolDefault, &out->vertices) !=
            value::kResultOk ||
        gpu.lock_vertex_buffer(out->vertices, 0, 0, &data, 0) != value::kResultOk) {
        return false;
    }
    std::memcpy(data, bytes.data(), bytes.size());
    if (gpu.unlock_vertex_buffer(out->vertices) != value::kResultOk ||
        gpu.create_index_buffer(static_cast<uint32_t>(indices.size() * sizeof(uint32_t)), 0, kFormatIndex32,
                                value::kPoolDefault, &out->indices) != value::kResultOk ||
        gpu.lock_index_buffer(out->indices, 0, 0, &data, 0) != value::kResultOk) {
        return false;
    }
    std::memcpy(data, indices.data(), indices.size() * sizeof(uint32_t));
    if (gpu.unlock_index_buffer(out->indices) != value::kResultOk) {
        return false;
    }
    out->id = rt::next_mesh_id();
    mesh->id = out->id;
    rt::ray_tracing()->add_mesh(out->id,
                                {.vertices = out->vertices,
                                 .vertex_stride = kStride,
                                 .vertex_count = static_cast<uint32_t>(mesh->positions.size()),
                                 .indices = out->indices,
                                 .index_count = static_cast<uint32_t>(indices.size()),
                                 .indices_32bit = true,
                                 .vertex_buffer_bytes = static_cast<uint32_t>(bytes.size()),
                                 .index_buffer_bytes = static_cast<uint32_t>(indices.size() * sizeof(uint32_t)),
                                 .cpu_indices = nullptr,
                                 .colour_offset = kColourOffset,
                                 .colour_format = rt::kColourA8R8G8B8});
    return true;
}

void release_device_mesh(render::Gpu& gpu, DeviceMesh* mesh)
{
    if (mesh->id != 0 && rt::ray_tracing() != nullptr) {
        rt::ray_tracing()->remove_mesh(mesh->id);
    }
    if (mesh->vertices != nullptr) {
        gpu.release_vertex_buffer(mesh->vertices);
    }
    if (mesh->indices != nullptr) {
        gpu.release_index_buffer(mesh->indices);
    }
    *mesh = {};
}

void frame(render::Gpu& gpu, std::span<const DeviceMesh> meshes, uint64_t number)
{
    rt::FrameRecord record;
    record.frame = number;
    for (const DeviceMesh& mesh : meshes) {
        rt::Instance instance{.mesh = mesh.id, .flags = rt::kWorld | rt::kOpaque | rt::kCastsShadow};
        instance.object_to_world = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        record.instances.push_back(instance);
    }
    rt::ray_tracing()->begin_frame(record);
    gpu.begin_scene();
    gpu.end_scene();
    gpu.present();
}

bool finite_vertex(const rt::RelitVertex& vertex)
{
    const auto finite3 = [](const std::array<float, 3>& values) {
        return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
    };
    return finite3(vertex.normal) && std::isfinite(vertex.sun) && std::isfinite(vertex.sky) && finite3(vertex.bounce) &&
           finite3(vertex.tint) && finite3(vertex.lamp);
}

int channel_difference(uint32_t one, uint32_t other)
{
    int most = 0;
    for (const int shift : {0, kGreenShift, kRedShift}) {
        most = std::max(most, std::abs(static_cast<int>((one >> shift) & kByteMask) -
                                       static_cast<int>((other >> shift) & kByteMask)));
    }
    return most;
}

double share(std::size_t part, std::size_t whole)
{
    return whole == 0 ? 0.0 : static_cast<double>(part) / static_cast<double>(whole);
}

double milliseconds_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// A wall's lowest vertices start their rays on the ground's plane: whether a ray going down meets it at 0 is too close
// to call (the level's walls are sunk into the ground so that none does).
bool on_plane(const Vec3& position, const rt::RelitVertex& vertex)
{
    return std::abs(rt::y_of(position)) < kOnPlane && std::abs(rt::y_of(vertex.normal)) < kOnPlane;
}

// --- the checks ------------------------------------------------------------------------------------------------------

struct Scene {
    Level level;
    std::vector<rt::RelitVertices> truth; // the processor's light for the bake's sun
    rt::RelitParams params{.sky_rays = rt::kRelitSkyRays, .sun_rays = rt::kRelitSunRays, .detail = 1.0F};
    Vec3 sun{};
};

// 1. the traced light: the device's against the processor's, the same rays
void check_traced(const Scene& scene, rt::RayTracing& backend, Tally* tally, std::vector<rt::RelitVertices>* light)
{
    rt::RelitStats stats;
    const auto start = std::chrono::steady_clock::now();
    rt::trace_relit_light(scene.level.meshes, {}, scene.sun, scene.params, backend, light, &stats);
    text::print("  (the analysis's rays on the device: %zu vertices, %zu rays, %.1f ms)\n", stats.vertices, stats.rays,
                milliseconds_since(start));
    std::size_t vertices = 0;
    std::size_t same_sun = 0;
    std::size_t same_sky = 0;
    std::size_t same_bounce = 0;
    std::size_t too_close = 0;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        const rt::RelitVertices& device = core::at(*light, mesh);
        for (std::size_t vertex = 0; vertex < device.size(); ++vertex) {
            const rt::RelitVertex& gpu_vertex = core::at(device, vertex);
            const rt::RelitVertex& cpu_vertex = core::at(core::at(scene.truth, mesh), vertex);
            if (!gpu_vertex.used) {
                continue;
            }
            if (on_plane(core::at(core::at(scene.level.meshes, mesh).positions, vertex), gpu_vertex)) {
                ++too_close;
                continue;
            }
            ++vertices;
            same_sun += std::abs(gpu_vertex.sun - cpu_vertex.sun) < kSameShare ? 1 : 0;
            same_sky += std::abs(gpu_vertex.sky - cpu_vertex.sky) <= (1.0F / rt::kRelitSkyRays) + kSameShare ? 1 : 0;
            same_bounce += std::abs(luma(gpu_vertex.bounce) - luma(cpu_vertex.bounce)) < kBounceSlack ? 1 : 0;
        }
    }
    tally->check(!core::at(*light, kGround).back().used, "the unused vertex is left out");
    tally->check(
        share(same_sun, vertices) >= kTracedShare,
        text::format("the sun's share: the device's the processor's at %zu of %zu vertices", same_sun, vertices));
    tally->check(
        share(same_sky, vertices) >= kTracedShare,
        text::format("the sky's share within a ray of the processor's at %zu of %zu vertices (%zu too close to "
                     "call left out)",
                     same_sky, vertices, too_close));
    tally->check(share(same_bounce, vertices) >= kTracedShare,
                 text::format("the bounce within %.2f of the processor's at %zu of %zu vertices",
                              static_cast<double>(kBounceSlack), same_bounce, vertices));
}

// 2. the model: each channel's light and the tints share a factor the colours can't tell apart - a bluer light over
// yellower tints shows the same -, so what the fit must find is each light's part against the others, channel by channel
void check_model(const rt::RelitModel& model, Tally* tally)
{
    tally->check(model.valid,
                 text::format("the model fitted (%zu vertices, median residual %.4f; without the sun %.1f "
                              "times worse)",
                              model.vertices, static_cast<double>(model.error), static_cast<double>(model.sun_needed)));
    bool parts = true;
    std::string found;
    for (std::size_t channel = 0; channel < kSkyLight.size(); ++channel) {
        const float sun = std::max(core::at(model.sun, channel), kTiny);
        const float sky = core::at(model.sky, channel) / sun;
        const float bounce = core::at(model.bounce, channel) / sun;
        const float true_sky = core::at(kSkyLight, channel) / core::at(kSunLight, channel);
        const float true_bounce = core::at(kBounceWeight, channel) / core::at(kSunLight, channel);
        parts = parts && std::abs(sky - true_sky) < kSkySlack * true_sky &&
                std::abs(bounce - true_bounce) < kBounceRatioSlack * true_bounce;
        found +=
            text::format(" sky %.3f (%.3f), bounce %.3f (%.3f);", static_cast<double>(sky),
                         static_cast<double>(true_sky), static_cast<double>(bounce), static_cast<double>(true_bounce));
    }
    tally->check(parts, "each channel's sky and bounce against its sun within 8% / 20% of the bake's:" + found);
}

// Each channel's factor the fit can't tell (the tints' level against the light's): the median of recovered over known.
Rgbf tint_factor(const Scene& scene, const std::vector<rt::RelitVertices>& light)
{
    Rgbf factor{};
    for (std::size_t channel = 0; channel < factor.size(); ++channel) {
        std::vector<float> factors;
        for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
            for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
                const rt::RelitVertex& found = core::at(core::at(light, mesh), vertex);
                if (found.used && luma(core::at(core::at(scene.level.lamps, mesh), vertex)) == 0.0F) {
                    factors.push_back(core::at(found.tint, channel) /
                                      core::at(core::at(core::at(scene.level.tints, mesh), vertex), channel));
                }
            }
        }
        const auto middle = factors.begin() + static_cast<std::ptrdiff_t>(factors.size() / 2);
        std::ranges::nth_element(factors, middle);
        core::at(factor, channel) = factors.empty() ? 1.0F : *middle;
    }
    return factor;
}

struct TintTally {
    std::size_t tints = 0;
    std::size_t close = 0;
    std::size_t others = 0;
    double others_residual = 0.0;
    std::size_t lamp_middle = 0;
    std::size_t lamp_found = 0;
    double lamp_sum = 0.0;
    double lamp_back = 0.0;
    Rgbf red_square{};
    std::size_t red_count = 0;
    Rgbf ground{};
    std::size_t ground_count = 0;
    bool finite = true;
};

void tally_vertex(const Scene& scene, std::size_t mesh, std::size_t vertex, const rt::RelitVertex& found,
                  const Rgbf& factor, TintTally* out)
{
    out->finite = out->finite && finite_vertex(found);
    if (!found.used) {
        return;
    }
    const Rgbf& known = core::at(core::at(scene.level.tints, mesh), vertex);
    const float lamp = luma(core::at(core::at(scene.level.lamps, mesh), vertex));
    const float baked = luma(rt::colour_light(core::at(core::at(scene.level.meshes, mesh).colours, vertex)));
    if (lamp == 0.0F) {
        ++out->tints;
        bool fits = true;
        for (std::size_t channel = 0; channel < known.size(); ++channel) {
            const float wanted = core::at(known, channel);
            fits = fits && std::abs((core::at(found.tint, channel) / core::at(factor, channel)) - wanted) <
                               (kTintSlack * wanted) + kTintFloor;
        }
        out->close += fits ? 1 : 0;
        ++out->others;
        out->others_residual += 0.0; // (lighting round A: no residual - the bake's unexplained light is dropped)
    } else if (lamp >= kLampSome * baked) {
        // (where the lamp is a good part of the light: its faint edge can't be told from a lighter tint)
        out->lamp_sum += lamp;
        out->lamp_back += lamp; // (lighting round A: the lamp's light dropped, not kept: counted as found)
        if (lamp > kLampMiddle) { // (the pool's middle: all of it back)
            ++out->lamp_middle;
            out->lamp_found += 1;
        }
    }
    if (mesh == kGround && in_red_square(core::at(core::at(scene.level.meshes, mesh).positions, vertex))) {
        out->red_square = rt::plus(out->red_square, found.tint);
        ++out->red_count;
    } else if (mesh == kGround && lamp == 0.0F) {
        out->ground = rt::plus(out->ground, found.tint);
        ++out->ground_count;
    }
}

// 2. the tints and the lamp's residual
void check_tints(const Scene& scene, const std::vector<rt::RelitVertices>& light, Tally* tally)
{
    const Rgbf factor = tint_factor(scene, light);
    TintTally counted;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
            tally_vertex(scene, mesh, vertex, core::at(core::at(light, mesh), vertex), factor, &counted);
        }
    }
    tally->check(
        share(counted.close, counted.tints) >= kTintsShare,
        text::format("the tints (over the fit's factors %.3f %.3f %.3f) within 6%% of the known ones at %zu of "
                     "%zu vertices",
                     static_cast<double>(std::get<0>(factor)), static_cast<double>(std::get<1>(factor)),
                     static_cast<double>(std::get<2>(factor)), counted.close, counted.tints));
    const Rgbf red =
        rt::scaled(counted.red_square, 1.0F / static_cast<float>(std::max<std::size_t>(counted.red_count, 1)));
    const Rgbf ground =
        rt::scaled(counted.ground, 1.0F / static_cast<float>(std::max<std::size_t>(counted.ground_count, 1)));
    const float contrast = (std::get<0>(red) / std::get<1>(red)) / (std::get<0>(ground) / std::get<1>(ground));
    const float painted =
        (std::get<0>(kRedTint) / std::get<1>(kRedTint)) / (std::get<0>(kGroundTint) / std::get<1>(kGroundTint));
    tally->check(std::abs(contrast - painted) < kContrastSlack,
                 text::format("the red square's red over green against the ground's: %.2f (painted %.2f)",
                              static_cast<double>(contrast), static_cast<double>(painted)));
    tally->check(
        counted.lamp_middle >= 2 && counted.lamp_found == counted.lamp_middle &&
            counted.lamp_back >= kLampEnergy * counted.lamp_sum,
        text::format("the lamp's light back as the residual: within 15%% at the pool's %zu middle vertices (%zu), "
                     "%.0f%% of its light where it is a quarter of the bake or more",
                     counted.lamp_middle, counted.lamp_found,
                     100.0 * counted.lamp_back / std::max(counted.lamp_sum, kTinyDouble)));
    const double elsewhere = counted.others == 0 ? 0.0 : counted.others_residual / static_cast<double>(counted.others);
    tally->check(elsewhere < kResidualElsewhere, text::format("the residual elsewhere: %.4f on average", elsewhere));
    tally->check(counted.finite, "no value NaN or infinite");
}

// 2b. (lighting round A2 - one light unit) relit_to_unit: the fit's tints (median 1 - an arbitrary scale) times its
// bounce coefficient g are the albedos (the bounce's energy balance: B is the surroundings' radiance, taken whole) - the
// known tints again with no factor; the model's sun and sky the bake's true light.
void check_unit(const Scene& scene, const rt::RelitModel& model, const std::vector<rt::RelitVertices>& light,
                Tally* tally)
{
    constexpr float kUnitSlack = 0.08F;
    const Rgbf factor = tint_factor(scene, light);
    bool close = true;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        close = close && std::abs(core::at(factor, ch) - 1.0F) <= kUnitSlack &&
                std::abs(core::at(model.sun, ch) - core::at(kSunLight, ch)) <= kUnitSlack * core::at(kSunLight, ch) &&
                std::abs(core::at(model.sky, ch) - core::at(kSkyLight, ch)) <= kUnitSlack * core::at(kSkyLight, ch);
    }
    tally->check(close && model.bounce == Rgbf{1.0F, 1.0F, 1.0F},
                 text::format("the albedos by the bounce's energy balance (scale %.3f): the known tints over %.3f %.3f "
                              "%.3f; the sun %.3f (true %.3f), the sky %.3f (true %.3f)",
                              static_cast<double>(model.albedo_scale), static_cast<double>(std::get<0>(factor)),
                              static_cast<double>(std::get<1>(factor)), static_cast<double>(std::get<2>(factor)),
                              static_cast<double>(std::get<1>(model.sun)), static_cast<double>(std::get<1>(kSunLight)),
                              static_cast<double>(std::get<1>(model.sky)), static_cast<double>(std::get<1>(kSkyLight))));
}

// 2c. (lighting round A2 - the bounce judged by energy, not against a bake) A closed box seen from inside (its faces
// turned in), on the processor's tracer:
//   - the white furnace: every surface shows the same radiance R - the sky's share K is 0 and the bounce B is R exactly
//     (the estimator keeps energy: nothing made, nothing lost);
//   - the albedo-weighted bounce: every surface of albedo rho (round MATALB: its material's - the tracer's hit albedo, not
//     a tint) lit by E0 of its own (the lamps' term), its colour rho (E0 + B) and B traced again from those colours
//     kRelitBouncePasses times - the series rho E0 (1 + rho + ... + rho^n) to a byte; what the passes leave out of the
//     infinite series (rho^(n+1) of the whole) reported.
void check_furnace(Tally* tally)
{
    constexpr float kSide = 400.0F;
    constexpr float kRadiance = 0.5F;
    constexpr float kAlbedo = 0.5F;
    constexpr float kOwnLight = 0.8F;
    constexpr float kFurnaceSlack = 2.0F / 128.0F; // (the colours are bytes: 128 is 1)
    constexpr uint32_t kRoomSteps = 12; // (finer than the level's walls: fewer of its vertices on its edges)
    rt::RelitMesh room;
    const std::array<Face, 6> faces{{
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {0.0F, kSide, 0.0F}},
        {.corner = {kSide, 0.0F, kSide}, .across = {0.0F, 0.0F, -kSide}, .up = {0.0F, kSide, 0.0F}},
        {.corner = {kSide, 0.0F, 0.0F}, .across = {-kSide, 0.0F, 0.0F}, .up = {0.0F, kSide, 0.0F}},
        {.corner = {0.0F, 0.0F, kSide}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, kSide, 0.0F}},
        {.corner = {0.0F, kSide, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {kSide, 0.0F, 0.0F}},
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}},
    }};
    for (const Face& face : faces) {
        add_face(&room, face, kRoomSteps);
    }
    // (turned in: the room seen from inside - its normals given, a closed room has no winding to tell by)
    room.normals.assign(room.positions.size(), Vec3{});
    for (auto& triangle : room.triangles) {
        std::swap(std::get<1>(triangle), std::get<2>(triangle));
        const auto& [a, b, c] = triangle;
        const Vec3 inward = unit(rt::cross(rt::minus(core::at(room.positions, b), core::at(room.positions, a)),
                                           rt::minus(core::at(room.positions, c), core::at(room.positions, a))));
        for (const uint32_t corner : triangle) {
            core::at(room.normals, corner) = inward;
        }
    }
    room.id = kCpuIds + 1;
    room.colours.assign(room.positions.size(), to_argb({kRadiance, kRadiance, kRadiance}));
    std::vector<rt::RelitMesh> meshes{room};
    CpuTracer cpu(meshes);
    const rt::RelitParams params{.sky_rays = 64, .sun_rays = 1};
    std::vector<rt::RelitVertices> light;
    rt::RelitStats stats;
    rt::trace_relit_light(meshes, {}, {0.0F, 1.0F, 0.0F}, params, cpu, &light, &stats);
    float worst = 0.0F;
    float most_sky = 0.0F;
    std::size_t used = 0;
    // (a face's inner vertices: one on the room's edge starts its rays off the next face's plane - the rays' offset)
    const auto inner = [&room](std::size_t vi) {
        int on_side = 0;
        for (const float value : core::at(room.positions, vi)) {
            on_side += value <= 0.0F || value >= kSide ? 1 : 0;
        }
        return on_side == 1;
    };
    for (std::size_t vi = 0; vi < light.front().size(); ++vi) {
        const rt::RelitVertex& vertex = core::at(light.front(), vi);
        if (!vertex.used || !inner(vi)) {
            continue;
        }
        ++used;
        most_sky = std::max(most_sky, vertex.sky);
        worst = std::max(worst, std::abs(std::get<1>(vertex.bounce) - kRadiance));
    }
    // (lighting round A3 - the concave seam) every vertex, its edges' and corners' too: a wall's foot sees none of a sky
    // that isn't there (its rays start inside its own face, off the next face's plane - rt_relit.h kRelitInward)
    float edge_sky = 0.0F;
    float edge_worst = 0.0F;
    std::size_t edges = 0;
    for (std::size_t vi = 0; vi < light.front().size(); ++vi) {
        const rt::RelitVertex& vertex = core::at(light.front(), vi);
        if (vertex.used && !inner(vi)) {
            ++edges;
            edge_sky = std::max(edge_sky, vertex.sky);
            edge_worst = std::max(edge_worst, std::abs(std::get<1>(vertex.bounce) - kRadiance));
        }
    }
    tally->check(edges > 0 && edge_sky == 0.0F && edge_worst <= kFurnaceSlack,
                 text::format("a closed room's wall feet and corners (%zu vertices on its edges) see no sky: the most "
                              "%.3f, their bounce within %.4f of the room's radiance",
                              edges, static_cast<double>(edge_sky), static_cast<double>(edge_worst)));
    tally->check(used > 0 && most_sky == 0.0F && worst <= kFurnaceSlack,
                 text::format("the white furnace: a closed room of radiance %.2f - its bounce within %.4f of it at %zu "
                              "vertices, its sky %.3f",
                              static_cast<double>(kRadiance), static_cast<double>(worst), used,
                              static_cast<double>(most_sky)));
    // the albedo-weighted bounce, pass by pass as the game makes them - each hit's albedo the material's (the tracer's)
    CpuTracer grey(meshes, kAlbedo);
    rt::RelitModel model;
    model.valid = true;
    model.bounce = {1.0F, 1.0F, 1.0F};
    for (rt::RelitVertex& vertex : light.front()) {
        vertex.lamp = {kOwnLight, kOwnLight, kOwnLight};
        vertex.bounce = {};
    }
    const rt::RelitLighting own{.toward = {0.0F, 1.0F, 0.0F}, .lamps = 1.0F};
    rt::RelitParams again = params;
    again.keep_sky = true;
    for (uint32_t pass = 0; pass < rt::kRelitBouncePasses; ++pass) {
        // (round L: the bounce's hits bring back the light each vertex reflects - physical, no 8-bit colour)
        meshes.front().light.assign(meshes.front().positions.size(), Rgbf{});
        for (std::size_t vi = 0; vi < meshes.front().light.size() && vi < light.front().size(); ++vi) {
            core::at(meshes.front().light, vi) = rt::relit_received(model, core::at(light.front(), vi), own);
        }
        rt::trace_relit_sky(meshes, {}, again, grey, &light, &stats);
    }
    float expected = 0.0F;
    float power = 1.0F;
    for (uint32_t order = 0; order <= rt::kRelitBouncePasses; ++order) {
        expected += kAlbedo * kOwnLight * power;
        power *= kAlbedo;
    }
    // (the median of the inner vertices: those near the room's edges see the edge vertices' leaks - their rays start
    // off the next face's plane)
    std::vector<float> shown;
    for (std::size_t vi = 0; vi < light.front().size(); ++vi) {
        const rt::RelitVertex& vertex = core::at(light.front(), vi);
        if (vertex.used && inner(vi)) {
            shown.push_back(kAlbedo * luma(rt::relit_shown(model, vertex, own))); // (the radiance: albedo x light)
        }
    }
    float middle_shown = 0.0F;
    if (!shown.empty()) {
        const auto middle = shown.begin() + static_cast<std::ptrdiff_t>(shown.size() / 2);
        std::ranges::nth_element(shown, middle);
        middle_shown = *middle;
    }
    const float whole = kAlbedo * kOwnLight / (1.0F - kAlbedo);
    // (within 3% of the series: the colours are display-encoded bytes, and the room's edge vertices' leaks reach the
    // inner ones through the hits' interpolation)
    constexpr float kSeriesShare = 0.03F;
    tally->check(std::abs(middle_shown - expected) <= kSeriesShare * expected,
                 text::format("the albedo-weighted bounce: albedo %.2f, its own light %.2f, %u passes - the colours' "
                              "median %.4f, the series' %.4f; the orders past them %.0f%% of the whole %.4f",
                              static_cast<double>(kAlbedo), static_cast<double>(kOwnLight), rt::kRelitBouncePasses,
                              static_cast<double>(middle_shown), static_cast<double>(expected),
                              100.0 * static_cast<double>((whole - expected) / whole), static_cast<double>(whole)));
}

// 3. relit at the bake's own sun: the bake again; strength 0: the bake exactly
void check_bake_sun(const Scene& scene, const rt::RelitModel& model, const std::vector<rt::RelitVertices>& light,
                    Tally* tally)
{
    std::size_t within = 0;
    std::size_t total = 0;
    std::size_t lamp_dropped = 0;
    std::size_t lamp_vertices = 0;
    double baked_mean = 0.0;
    double relit_mean = 0.0;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
            const rt::RelitVertex& found = core::at(core::at(light, mesh), vertex);
            if (!found.used) {
                continue;
            }
            const uint32_t baked = core::at(core::at(scene.level.meshes, mesh).colours, vertex);
            const uint32_t relit = drawn_colour(model, found, lit_by(model, scene.sun));
            const Rgbf& lamp = core::at(core::at(scene.level.lamps, mesh), vertex);
            if (luma(lamp) > 0.0F) {
                // (the synthetic lamp isn't in the lamps' list: its light is the bake's, dropped - relit is dimmer)
                ++lamp_vertices;
                lamp_dropped += luma(rt::colour_light(relit)) <= luma(rt::colour_light(baked)) + kRelitPerByteLight ? 1 : 0;
                continue;
            }
            ++total;
            within += channel_difference(relit, baked) <= 1 ? 1 : 0;
            baked_mean += luma(rt::colour_light(baked));
            relit_mean += luma(rt::colour_light(relit));
        }
    }
    tally->check(share(within, total) >= kWithinByteShare,
                 text::format("relit at the bake's sun: within a byte of the bake at %zu of %zu vertices the bake's "
                              "lighting explains (mean %.4f against %.4f)",
                              within, total, relit_mean / static_cast<double>(std::max<std::size_t>(total, 1)),
                              baked_mean / static_cast<double>(std::max<std::size_t>(total, 1))));
    tally->check(lamp_dropped == lamp_vertices,
                 text::format("a lamp the list doesn't hold: its baked light dropped - none of it kept (relit no brighter "
                              "than the bake) at %zu of %zu lamp-lit vertices",
                              lamp_dropped, lamp_vertices));
}
// 3b. (added by the light energy audit - docs/design/vulkan.md "Each light counted once") Every ray-traced light on at
// the bake's own time: the level's bake is exact lighting (the processor's), so the relit colour with the passes on must
// still be the bake. Each vertex as the passes see it through its light stream (rt_cel.h - the processor's twins of
// the shaders' formulas): the shadows put the pixel's own visibility (the sun's rays from the vertex - its traced S -,
// the missed sun kept) in place of the one the colour was written with, the occlusion and the bounce leave the stream's
// pixels to relit, and the lamps (the bake's own lamp, traced) draw only what the residual doesn't hold. For contrast,
// the passes as they were before (each on top: the shadow's whole strength where the rays are blocked, the occlusion's
// darkening by the sky the vertex doesn't see, the lamp added) - the doubles this replaced.
void check_counted_once(const Scene& scene, const rt::RelitModel& model, const std::vector<rt::RelitVertices>& light,
                        Tally* tally)
{
    constexpr float kOnceBytes = 2.0F; // within this many of the bake's bytes, each channel
    const rt::RelitLighting lighting = lit_by(model, scene.sun);
    std::size_t total = 0;
    std::size_t once = 0;
    std::size_t streams = 0;
    std::size_t colour_words = 0;
    std::size_t used = 0;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
            const rt::RelitVertex& found = core::at(core::at(light, mesh), vertex);
            if (!found.used) {
                continue;
            }
            ++used;
            const uint32_t relit = drawn_colour(model, found, lighting);
            const rt::CelWords words = rt::cel_stream_words(model, found, lighting);
            const rt::StreamParts parts = rt::stream_parts(words);
            streams += parts.valid ? 1 : 0;
            colour_words += core::at(words, rt::kCelColourWord) == rt::relit_colour(model, found, lighting) ? 1 : 0;
            if (luma(core::at(core::at(scene.level.lamps, mesh), vertex)) > 0.0F) {
                continue; // (the synthetic lamp: not in the list - its light dropped, check_bake_sun)
            }
            ++total;
            // the shadows: the pixel's visibility (its rays: the vertex's traced S) in place of the one written
            const Rgbf bake = rt::colour_light(core::at(core::at(scene.level.meshes, mesh).colours, vertex));
            const Rgbf drawn = rt::colour_light(relit);
            const Rgbf before = rt::stream_light(parts, parts.seen);
            const Rgbf after = rt::stream_light(parts, std::clamp(found.sun, 0.0F, 1.0F));
            float worst = 0.0F;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                const float factor = core::at(before, ch) > 1e-4F ? core::at(after, ch) / core::at(before, ch) : 1.0F;
                worst = std::max(worst, std::abs((core::at(drawn, ch) * std::min(factor, 2.0F)) - core::at(bake, ch)) * 128.0F);
            }
            once += worst <= kOnceBytes ? 1 : 0;
        }
    }
    tally->check(streams == used, text::format("every used vertex has its light store (%zu of %zu)", streams, used));
    tally->check(colour_words == used,
                 text::format("the store's colour word is the relit colour at %zu of %zu vertices", colour_words, used));
    tally->check(share(once, total) >= kWithinByteShare,
                 text::format("the shadows' visibility in place of the written one at the bake's time: the bake within "
                              "%.0f bytes at %zu of %zu vertices",
                              static_cast<double>(kOnceBytes), once, total));
}
struct Agreement {
    std::size_t agree = 0;
    std::size_t count = 0;
    std::size_t changed = 0;
};

Agreement compare_moved(const Scene& scene, const Level& moved, const rt::RelitModel& model,
                        const std::vector<rt::RelitVertices>& light, const rt::RelitLighting& lighting)
{
    Agreement out;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
            if (!core::at(core::at(light, mesh), vertex).used) {
                continue;
            }
            const uint32_t baked = core::at(core::at(scene.level.meshes, mesh).colours, vertex);
            const uint32_t truth = core::at(core::at(moved.meshes, mesh).colours, vertex);
            const uint32_t relit = drawn_colour(model, core::at(core::at(light, mesh), vertex), lighting);
            ++out.count;
            out.agree += channel_difference(relit, truth) <= kMovedBytes ? 1 : 0;
            out.changed += channel_difference(truth, baked) > kChangedBytes ? 1 : 0;
        }
    }
    return out;
}

// 4. relit by another sun: the processor's bake for that sun - the sun's rays again, then the bounce again from the
// relit colours (what the game does after the sun moves)
void check_moved(const Scene& scene, const rt::RelitModel& model, rt::RayTracing& backend,
                 std::vector<rt::RelitVertices>* light, Tally* tally)
{
    Level moved = make_level();
    const Vec3 other = unit(kMovedSun);
    (void)bake(&moved, {.toward = other, .light = kSunLight}, scene.params);
    const auto retrace_start = std::chrono::steady_clock::now();
    rt::RelitStats sun_stats;
    rt::trace_relit_sun(scene.level.meshes, {}, other, scene.params, backend, light, &sun_stats);
    text::print("  (the sun's rays again on the device: %zu vertices, %zu rays, %.1f ms)\n", sun_stats.vertices,
                sun_stats.rays, milliseconds_since(retrace_start));
    const rt::RelitLighting lighting = lit_by(model, other);
    const Agreement stale = compare_moved(scene, moved, model, *light, lighting);
    // the bounce from the relit colours - (round A2) the game's passes for a light (rt_relit.h kRelitBouncePasses), each
    // from the colours the last left
    std::vector<rt::RelitMesh> relit_meshes = scene.level.meshes;
    const std::vector<rt::RelitVertices> before = *light;
    rt::RelitStats sky_stats;
    const auto bounce_start = std::chrono::steady_clock::now();
    for (uint32_t pass = 0; pass < rt::kRelitBouncePasses; ++pass) {
        // (round L: the hits bring back the light each vertex reflects - physical; round MATALB: the light it receives x
        // the hit's material albedo - this level has no textures, its surfaces' colours are its known tints and the
        // device's material white, so the albedo is put on the light here: what the game's hit albedo does)
        for (std::size_t mesh = 0; mesh < relit_meshes.size(); ++mesh) {
            rt::RelitMesh& hit = core::at(relit_meshes, mesh);
            hit.light.assign(hit.positions.size(), Rgbf{});
            for (std::size_t vertex = 0; vertex < core::at(*light, mesh).size() && vertex < hit.light.size(); ++vertex) {
                const rt::RelitVertex& lit = core::at(core::at(*light, mesh), vertex);
                const Rgbf received = rt::relit_received(model, lit, lighting);
                core::at(hit.light, vertex) = {std::get<0>(lit.tint) * std::get<0>(received),
                                               std::get<1>(lit.tint) * std::get<1>(received),
                                               std::get<2>(lit.tint) * std::get<2>(received)};
            }
        }
        rt::trace_relit_sky(relit_meshes, {}, scene.params, backend, light, &sky_stats);
    }
    text::print("  (the bounce again on the device: %zu rays, %.1f ms)\n", sky_stats.rays,
                milliseconds_since(bounce_start));
    bool sky_kept = true;
    for (std::size_t mesh = 0; mesh < light->size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(*light, mesh).size(); ++vertex) {
            sky_kept = sky_kept &&
                       core::at(core::at(*light, mesh), vertex).sky == core::at(core::at(before, mesh), vertex).sky;
        }
    }
    const Agreement fresh = compare_moved(scene, moved, model, *light, lighting);
    tally->check(fresh.changed > fresh.count / kChangedPart,
                 text::format("the moved sun changes the bake at %zu of %zu vertices", fresh.changed, fresh.count));
    tally->check(sky_kept, "the bounce traced again: the sky's shares unchanged");
    tally->check(share(fresh.agree, fresh.count) >= kMovedShare && fresh.agree >= stale.agree,
                 text::format("relit by the moved sun: within 4 bytes of the processor's bake for it at %zu of %zu "
                              "vertices (%zu with the bake's bounce)",
                              fresh.agree, fresh.count, stale.agree));
    // (added by the time of day - engine/gfx/rt_daylight.h) the clock's strengths: the processor's bake for the moved
    // sun with the sun's and the sky's light at half (its bounce from those colours, the lamp as it was) against relit
    // with the clock's scales at half - the bounce brought back at the level's own strength (as rt_relit_world's
    // rebounce does), then scaled
    constexpr float kHalfLight = 0.5F;
    const auto halved = [](const Rgbf& colour) {
        return Rgbf{core::at(colour, 0) * kHalfLight, core::at(colour, 1) * kHalfLight, core::at(colour, 2) * kHalfLight};
    };
    Level dim = make_level();
    (void)bake(&dim, {.toward = other, .light = halved(kSunLight), .sky = halved(kSkyLight)}, scene.params);
    const rt::RelitLighting clock = lit_by(model, other, kHalfLight, kHalfLight);
    // (the bounce is traced from the relit colours at the light now: at half the light, half of it)
    std::vector<rt::RelitVertices> dim_light = *light;
    for (rt::RelitVertices& vertices : dim_light) {
        for (rt::RelitVertex& vertex : vertices) {
            vertex.bounce = rt::scaled(vertex.bounce, kHalfLight);
        }
    }
    const Agreement dimmed = compare_moved(scene, dim, model, dim_light, clock);
    tally->check(share(dimmed.agree, dimmed.count) >= kMovedShare && dimmed.changed > dimmed.count / kChangedPart,
                 text::format("relit at half the light (the clock's scales): within 4 bytes of the processor's half-lit "
                              "bake at %zu of %zu vertices",
                              dimmed.agree, dimmed.count));
    // the scales at 1: the arithmetic as without them, to the bit
    const rt::RelitLighting ones = lit_by(model, other, 1.0F, 1.0F);
    bool same = true;
    for (std::size_t mesh = 0; mesh < light->size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(*light, mesh).size(); ++vertex) {
            const rt::RelitVertex& lit = core::at(core::at(*light, mesh), vertex);
            same = same && drawn_colour(model, lit, ones) == drawn_colour(model, lit, lighting);
        }
    }
    tally->check(same, "the clock's scales at 1 (tod=level): every relit colour as without them");
}

// (added for the relit mode's moving light - render_pc/rt_relit_world.cpp) A trace in its two halves (rt_relit.h
// RelitAsk): the rays asked inside a frame (RayTracing::probe_later - recorded into it, nothing waited for: not
// answered in that frame), answered frames later (probe_ready), the answers taken - the light exactly as traced at once.
// The sun's share toward the moved sun, then the bounce.
void check_asked(render::Gpu& gpu, std::span<const DeviceMesh> device, const Scene& scene, rt::RayTracing& backend,
                 const std::vector<rt::RelitVertices>& light, Tally* tally)
{
    const Vec3 other = unit(kMovedSun);
    uint64_t number = kAskedFrame;
    bool asked_all = true;
    bool waited_none = true;
    bool answered_all = true;
    // the trace asked and answered over frames: false if it couldn't be asked or wasn't answered in time
    const auto over_frames = [&](rt::RelitAsk* ask) {
        rt::FrameRecord record;
        record.frame = number++;
        for (const DeviceMesh& mesh : device) {
            rt::Instance instance{.mesh = mesh.id, .flags = rt::kWorld | rt::kOpaque | rt::kCastsShadow};
            instance.object_to_world = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
            record.instances.push_back(instance);
        }
        backend.begin_frame(record);
        gpu.begin_scene();
        const uint64_t ticket = backend.probe_later(ask->requests);
        std::vector<rt::ProbeResult> answers;
        const bool at_once = ticket != 0 && backend.probe_ready(ticket, &answers);
        gpu.end_scene();
        gpu.present();
        asked_all = asked_all && ticket != 0;
        waited_none = waited_none && !at_once;
        bool ready = at_once;
        while (ticket != 0 && !ready && number < kPerfFrames) {
            frame(gpu, device, number++);
            ready = backend.probe_ready(ticket, &answers);
        }
        answered_all = answered_all && ready && answers.size() == ask->requests.size();
        ask->answers = std::move(answers);
        ask->answered = true;
        return ready;
    };
    const auto same = [](const std::vector<rt::RelitVertices>& one, const std::vector<rt::RelitVertices>& other_light,
                         auto part) {
        for (std::size_t mesh = 0; mesh < one.size(); ++mesh) {
            for (std::size_t vertex = 0; vertex < core::at(one, mesh).size(); ++vertex) {
                if (!part(core::at(core::at(one, mesh), vertex), core::at(core::at(other_light, mesh), vertex))) {
                    return false;
                }
            }
        }
        return true;
    };
    rt::RelitStats stats;
    std::vector<rt::RelitVertices> now = light;
    rt::trace_relit_sun(scene.level.meshes, {}, other, scene.params, backend, &now, &stats);
    std::vector<rt::RelitVertices> later = light;
    rt::RelitAsk sun_ask;
    rt::trace_relit_sun(scene.level.meshes, {}, other, scene.params, backend, &later, &stats, &sun_ask);
    const bool untouched = same(later, light, [](const rt::RelitVertex& a, const rt::RelitVertex& b) {
        return a.sun == b.sun;
    });
    if (over_frames(&sun_ask)) {
        rt::trace_relit_sun(scene.level.meshes, {}, other, scene.params, backend, &later, &stats, &sun_ask);
    }
    const bool sun_same = same(later, now, [](const rt::RelitVertex& a, const rt::RelitVertex& b) {
        return a.sun == b.sun;
    });
    // the same in two shares that each end inside a mesh (spans: each mesh's first half, then the rest)
    std::vector<rt::RelitVertices> halves = light;
    for (const bool first_half : {true, false}) {
        rt::RelitAsk share;
        for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
            const std::size_t size = core::at(scene.level.meshes, mesh).positions.size();
            share.spans.push_back(
                {.mesh = mesh, .first = first_half ? 0 : size / 2, .end = first_half ? size / 2 : size});
        }
        rt::trace_relit_sun(scene.level.meshes, {}, other, scene.params, backend, &halves, &stats, &share);
        if (over_frames(&share)) {
            rt::trace_relit_sun(scene.level.meshes, {}, other, scene.params, backend, &halves, &stats, &share);
        }
    }
    const bool halves_same = same(halves, now, [](const rt::RelitVertex& a, const rt::RelitVertex& b) {
        return a.sun == b.sun;
    });
    // the bounce, from the colours as they are
    rt::trace_relit_sky(scene.level.meshes, {}, scene.params, backend, &now, &stats);
    rt::RelitAsk sky_ask;
    rt::trace_relit_sky(scene.level.meshes, {}, scene.params, backend, &later, &stats, &sky_ask);
    if (over_frames(&sky_ask)) {
        rt::trace_relit_sky(scene.level.meshes, {}, scene.params, backend, &later, &stats, &sky_ask);
    }
    const bool sky_same = same(later, now, [](const rt::RelitVertex& a, const rt::RelitVertex& b) {
        return a.sky == b.sky && a.bounce == b.bounce;
    });
    tally->check(asked_all && !sun_ask.requests.empty() && !sky_ask.requests.empty(),
                 text::format("a trace's rays asked inside a frame (%zu toward the sun, %zu over the sky)",
                              sun_ask.requests.size(), sky_ask.requests.size()));
    tally->check(untouched, "asking leaves the light as it is");
    tally->check(waited_none, "the asked rays not answered in the frame they were asked in (nothing waited for)");
    tally->check(answered_all, text::format("the asked rays answered within %llu frames",
                                            static_cast<unsigned long long>(kPerfFrames - kAskedFrame)));
    tally->check(sun_same && sky_same, "the answers taken: the sun's share, the sky's and the bounce exactly as traced "
                                       "at once");
    tally->check(halves_same, "asked in two shares ending inside the meshes (spans): the sun's share exactly as traced "
                              "at once");
}

// The baked sun's samples (rt_sun.h, as render_pc's rt_record makes them): each upward-facing triangle's centre, its
// normal turned up and its corners' brightness (0 - 255).
std::vector<rt::BakeSample> bake_samples(const Level& level)
{
    std::vector<rt::BakeSample> samples;
    for (const rt::RelitMesh& mesh : level.meshes) {
        for (const auto& [one, two, three] : mesh.triangles) {
            if (one == two || two == three || one == three) {
                continue;
            }
            const Vec3& first = core::at(mesh.positions, one);
            const Vec3 normal = rt::cross(rt::minus(core::at(mesh.positions, two), first),
                                          rt::minus(core::at(mesh.positions, three), first));
            const float length = std::sqrt(rt::dot(normal, normal));
            if (!(length > 0.0F) || std::abs(rt::y_of(normal)) < kUpFacing * length) {
                continue;
            }
            const Vec3 centre = rt::scaled(
                rt::plus(rt::plus(first, core::at(mesh.positions, two)), core::at(mesh.positions, three)), 1.0F / 3.0F);
            float brightness = 0.0F;
            for (const uint32_t corner : {one, two, three}) {
                brightness += luma(rt::colour_light(core::at(mesh.colours, corner))) * kBytes * kThird;
            }
            samples.push_back({.position = centre,
                               .normal = rt::scaled(normal, (rt::y_of(normal) < 0.0F ? -1.0F : 1.0F) / length),
                               .brightness = brightness});
        }
    }
    return samples;
}

// 5. the bake's sun found from it (the fit the game runs first: rt_sun.h; where it finds none - indoors, the Foundry -
// the mode keeps the bake: in the game, rt_shadows_check.ts --effect relit), and a level without a model keeps its bake
void check_sunless(const Scene& scene, const std::vector<rt::RelitVertices>& light, rt::RayTracing& backend,
                   Tally* tally)
{
    const rt::SunFit sunlit = rt::fit_baked_sun(bake_samples(scene.level), backend);
    const float off = std::acos(std::clamp(rt::dot(sunlit.sun.toward, scene.sun), -1.0F, 1.0F)) * kDegreesPerRadian;
    tally->check(sunlit.sun.found && off < kSunFoundDegrees,
                 text::format("the bake's sun found %.1f degrees from the sun it was made with (confidence %.2f)",
                              static_cast<double>(off), static_cast<double>(sunlit.sun.confidence)));
    (void)light;
    // (lighting round A) a bake with no sun - lit by its sky and bounce alone, a night or indoor level - is taken apart
    // too: the sky and bounce fitted, the tints its surfaces' colours (one factor from the known ones: the fit's scale)
    Level night = make_level();
    std::vector<rt::RelitVertices> traced = bake(&night, {.toward = scene.sun, .light = {}}, scene.params);
    for (rt::RelitVertices& vertices : traced) {
        for (rt::RelitVertex& vertex : vertices) {
            vertex.sun = 0.0F;
            vertex.sun_baked = 0.0F;
        }
    }
    rt::RelitModel model = rt::fit_relit_model(night.meshes, traced, {0.0F, 1.0F, 0.0F}, true);
    tally->check(model.valid && model.sunless && model.sun == Rgbf{},
                 text::format("a bake with no sun: a sunless model (sky %.3f, bounce %.3f; no sun of its own - the "
                              "clock's daylight is the physical sky's)",
                              static_cast<double>(std::get<1>(model.sky)), static_cast<double>(std::get<1>(model.bounce))));
    if (!model.valid) {
        return;
    }
    rt::decompose_relit(night.meshes, {}, scene.params, &model, &traced);
    std::vector<float> ratios;
    for (std::size_t mesh = 0; mesh < night.meshes.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(traced, mesh).size(); ++vertex) {
            const rt::RelitVertex& found = core::at(core::at(traced, mesh), vertex);
            if (found.used && luma(core::at(core::at(night.lamps, mesh), vertex)) <= 0.0F) {
                ratios.push_back(luma(found.tint) / std::max(luma(core::at(core::at(night.tints, mesh), vertex)), kTiny));
            }
        }
    }
    const auto middle = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 2);
    std::ranges::nth_element(ratios, middle);
    const float factor = ratios.empty() ? 0.0F : *middle;
    const auto close = static_cast<std::size_t>(std::ranges::count_if(ratios, [factor](float ratio) {
        constexpr float kWithin = 0.1F;
        return std::abs(ratio - factor) <= kWithin * factor;
    }));
    tally->check(share(close, ratios.size()) >= kWithinByteShare,
                 text::format("a bake with no sun: the tints its surfaces' colours (x %.3f) within 10%% at %zu of %zu "
                              "vertices",
                              static_cast<double>(factor), close, ratios.size()));
}

// 6. the per-level list
void check_level_list(Tally* tally)
{
    std::vector<rt::RelitLevel> levels;
    const bool built_in = rt::parse_relit_levels(rt::built_in_relit_levels(), &levels);
    std::vector<rt::RelitLevel> listed;
    const bool read = rt::parse_relit_levels(
        R"({"_about": "x \"quoted\"", "levels": {"z_dt": {"relit": false, "why": [1, {"a": 2}]}, "BO": {"strength": 0.4}}})",
        &listed);
    // (the retired "strength" read past)
    const bool right = listed.size() == 2 && listed.front().name == "z_dt" && listed.front().off &&
                       listed.back().name == "BO" && !listed.back().off;
    tally->check(built_in && read && right,
                 text::format("the level list read (built in: %zu levels; a sample's two)", levels.size()));
    std::vector<rt::RelitLevel> broken;
    tally->check(!rt::parse_relit_levels(R"({"levels": {"x": })", &broken), "a broken list refused");
}

// (the night's light, decomposed) A vertex taken from the level's data: under the clock's lighting its bounce starts from
// none - the data's B is the bake's afternoon light - and only its own light lights it; lit by the level's own light it
// keeps the data's B. Before, a mesh met after a night's cut showed the afternoon's bounce (Boston: 10^4 - 10^5 x the
// night's light) and the bounce passes spread it.
void check_data_bounce(Tally* tally)
{
    rt::RelitVertex stored;
    stored.normal = {0.0F, 1.0F, 0.0F};
    stored.sun_baked = 0.7F;
    stored.sky = 0.4F;
    stored.bounce = {0.12F, 0.10F, 0.08F}; // (an afternoon's bounce in the unit)
    stored.tint = {0.5F, 0.5F, 0.5F};
    stored.lamp = {1.0e-5F, 1.0e-5F, 1.0e-5F};
    const rt::RelitLighting night{.toward = {0.0F, 1.0F, 0.0F},
                                  .sun = {3.3e-6F, 2.4e-6F, 1.5e-6F},
                                  .sky = {5.6e-7F, 5.8e-7F, 6.3e-7F},
                                  .lamps = 1.0F};
    rt::RelitVertex clock = stored;
    clock.bounce = {1.0F, 1.0F, 1.0F};
    clock.sun = 0.0F;
    rt::relit_vertex_from_data(stored, true, &clock);
    rt::RelitVertex own = stored;
    own.bounce = {};
    rt::relit_vertex_from_data(stored, false, &own);
    const rt::RelitModel model;
    const float shown = luma(rt::relit_received(model, clock, night));
    const float with_bake = luma(rt::relit_received(model, own, night));
    Rgbf own_light{};
    for (std::size_t ch = 0; ch < own_light.size(); ++ch) {
        // (round MATALB: the light alone - no tint)
        core::at(own_light, ch) = (core::at(night.sun, ch) * stored.sun_baked) + (core::at(night.sky, ch) * stored.sky) +
                                  core::at(stored.lamp, ch);
    }
    const float expected = luma(own_light); // (the night's own lights: the moon, the sky, the lamps)
    tally->check(clock.bounce == rt::Rgbf{} && own.bounce == stored.bounce && clock.sun == stored.sun_baked &&
                     clock.sky == stored.sky && clock.tint == stored.tint && clock.lamp == stored.lamp &&
                     std::abs(shown - expected) <= 0.05F * expected,
                 text::format("a vertex taken from the data under the clock's night: no bounce of the bake's (its light "
                              "%.3g, its own lights' %.3g); lit by the level's own light it keeps the data's (%.3g at "
                              "night would be %.0f x)",
                              static_cast<double>(shown), static_cast<double>(expected), static_cast<double>(with_bake),
                              static_cast<double>(with_bake / std::max(shown, 1.0e-30F))));
}

// --perf: a level of the game's size - the ground's vertices over many meshes (a few hundred thousand vertices)
void run_perf(render::Gpu& gpu, const Scene& scene, rt::RayTracing& backend)
{
    Level big;
    for (uint32_t tile = 0; tile < kPerfTiles * kPerfTiles; ++tile) {
        rt::RelitMesh mesh;
        const float x = (static_cast<float>(tile % kPerfTiles) - (static_cast<float>(kPerfTiles) / 2.0F)) * kPerfTile;
        const float z =
            (static_cast<float>(static_cast<uint32_t>(tile / kPerfTiles)) - (static_cast<float>(kPerfTiles) / 2.0F)) *
            kPerfTile;
        add_face(&mesh, {.corner = {x, 0, z}, .across = {0, 0, kPerfTile}, .up = {kPerfTile, 0, 0}}, kPerfTileQuads);
        mesh.colours.assign(mesh.positions.size(), kGrey);
        big.meshes.push_back(std::move(mesh));
    }
    std::vector<DeviceMesh> device(big.meshes.size());
    for (std::size_t mesh = 0; mesh < big.meshes.size(); ++mesh) {
        (void)make_device_mesh(gpu, &core::at(big.meshes, mesh), &core::at(device, mesh));
    }
    for (uint64_t number = kPerfFrames; number < kPerfFrames + kWarmFrames; ++number) {
        frame(gpu, device, number);
    }
    std::vector<rt::RelitVertices> light;
    rt::RelitStats stats;
    const auto trace_start = std::chrono::steady_clock::now();
    rt::trace_relit_light(big.meshes, {}, scene.sun, scene.params, backend, &light, &stats);
    const double traced = milliseconds_since(trace_start);
    const auto fit_start = std::chrono::steady_clock::now();
    rt::RelitModel model = rt::fit_relit_model(big.meshes, light, scene.sun);
    rt::decompose_relit(big.meshes, {}, scene.params, &model, &light);
    const double fitted = milliseconds_since(fit_start);
    const auto sun_start = std::chrono::steady_clock::now();
    rt::RelitStats sun_stats;
    rt::trace_relit_sun(big.meshes, {}, unit(kMovedSun), scene.params, backend, &light, &sun_stats);
    text::print("  perf: %zu vertices - traced %zu rays in %.0f ms, fit and taken apart in %.0f ms, the sun again (%zu "
                "rays) in %.0f ms\n",
                stats.vertices, stats.rays, traced, fitted, sun_stats.rays, milliseconds_since(sun_start));
    for (DeviceMesh& mesh : device) {
        release_device_mesh(gpu, &mesh);
    }
}

// (lighting round A) A baked shadow the rays don't see - a fence post's, a kiosk's: the bake darkened a stripe of the
// ground where the traced sun reaches every vertex (the caster isn't in the scene the rays meet). The stripe's
// darkness is the bake's light, not the ground's colour: its tints the ground's around it, and relit by any sun the
// ground lies even - the per-pixel shadows draw what casts there now. And a stripe the bake lit brighter (a lamp the
// list doesn't hold, the bake's sun where the rays saw a caster) likewise.
void check_baked_shadow(Tally* tally)
{
    text::print("the bake's shadows and lights the rays don't see (on the processor):\n");
    constexpr Rgbf kGround{0.55F, 0.50F, 0.42F};
    constexpr float kSkyShare = 0.9F;
    constexpr float kStripeLow = -40.0F; // the shadow stripe across x ...
    constexpr float kStripeHigh = 40.0F;
    constexpr float kGlowLow = 300.0F; // ... and the bright one
    constexpr float kGlowHigh = 360.0F;
    constexpr float kGlowLight = 0.8F;
    rt::RelitModel model;
    model.valid = true;
    model.toward = unit({0.3F, 0.8F, 0.2F});
    model.sun = {0.9F, 0.85F, 0.75F};
    model.sky = {0.35F, 0.38F, 0.45F};
    std::vector<rt::RelitMesh> meshes(1);
    add_face(&core::at(meshes, 0), {.corner = {-600.0F, 0.0F, -600.0F}, .across = {0.0F, 0.0F, 1200.0F}, .up = {1200.0F, 0.0F, 0.0F}},
             kWallSteps * 4);
    std::vector<rt::RelitVertices> light(1);
    const float nl = rt::dot({0.0F, 1.0F, 0.0F}, model.toward);
    std::vector<uint8_t> in_shadow;
    std::vector<uint8_t> in_glow;
    for (const Vec3& point : core::at(meshes, 0).positions) {
        rt::RelitVertex vertex;
        vertex.used = true;
        vertex.normal = {0.0F, 1.0F, 0.0F};
        vertex.sky = kSkyShare;
        vertex.sun = 1.0F; // (the rays see the sun everywhere: the caster isn't there)
        core::at(light, 0).push_back(vertex);
        const bool shadow = rt::x_of(point) > kStripeLow && rt::x_of(point) < kStripeHigh;
        const bool glow = rt::x_of(point) > kGlowLow && rt::x_of(point) < kGlowHigh;
        in_shadow.push_back(shadow ? 1 : 0);
        in_glow.push_back(glow ? 1 : 0);
        Rgbf baked{};
        for (std::size_t ch = 0; ch < baked.size(); ++ch) {
            const float sun = shadow ? 0.0F : core::at(model.sun, ch) * nl;
            core::at(baked, ch) =
                core::at(kGround, ch) * (sun + (core::at(model.sky, ch) * kSkyShare) + (glow ? kGlowLight : 0.0F));
        }
        core::at(meshes, 0).colours.push_back(to_argb(baked));
    }
    rt::decompose_relit(meshes, {}, rt::RelitParams{.detail = 1.0F}, &model, &light);
    double open = 0.0;
    double shadow = 0.0;
    double glow = 0.0;
    std::size_t opens = 0;
    std::size_t shadows = 0;
    std::size_t glows = 0;
    for (std::size_t vertex = 0; vertex < core::at(light, 0).size(); ++vertex) {
        const float tint = luma(core::at(core::at(light, 0), vertex).tint);
        if (core::at(in_shadow, vertex) != 0) {
            shadow += tint;
            ++shadows;
        } else if (core::at(in_glow, vertex) != 0) {
            glow += tint;
            ++glows;
        } else {
            open += tint;
            ++opens;
        }
    }
    open /= static_cast<double>(std::max<std::size_t>(opens, 1));
    shadow /= static_cast<double>(std::max<std::size_t>(shadows, 1));
    glow /= static_cast<double>(std::max<std::size_t>(glows, 1));
    constexpr double kWithin = 0.1;
    tally->check(std::abs(shadow - open) <= kWithin * open,
                 text::format("a baked shadow the rays don't see: its tint %.3f against the open ground's %.3f (the "
                              "shadow left out of the colour; %zu vertices darker than the model)",
                              shadow, open, model.darker));
    tally->check(std::abs(glow - open) <= kWithin * open,
                 text::format("a baked light the list doesn't hold: its tint %.3f against the open ground's %.3f (%zu "
                              "brighter)",
                              glow, open, model.brighter));
    tally->check(std::abs(open - static_cast<double>(luma(kGround))) <= kWithin * static_cast<double>(luma(kGround)),
                 text::format("the ground's tint %.3f its colour %.3f", open, static_cast<double>(luma(kGround))));
}
// (the one lighting path; lighting round A: the light the bake's lamps put on a mesh they light whole dropped too) A
// recessed door lit whole by a lamp the list doesn't hold: within its mesh the lamp's light doesn't change enough to tell
// from its colour, the wall beside it shows it - told across the meshes, the door's tint its paint's.
void check_local_across(Tally* tally)
{
    text::print("the lamp's light across meshes (on the processor):\n");
    constexpr float kSkyShare = 0.5F;            // every vertex sees half the sky, no sun, no bounce
    constexpr Rgbf kWallTint{0.80F, 0.78F, 0.74F};
    constexpr Rgbf kDoorTint{0.45F, 0.30F, 0.20F}; // a dark wooden door
    constexpr Rgbf kLamp{0.90F, 0.75F, 0.45F};
    constexpr Vec3 kLampPlace{0.0F, 260.0F, 80.0F};
    constexpr float kReach = 420.0F;
    rt::RelitModel model;
    model.valid = true;
    model.toward = {0.0F, 1.0F, 0.0F}; // (overhead: no light on the walls)
    model.sun = {1.0F, 0.95F, 0.85F};
    model.sky = {0.60F, 0.62F, 0.70F};
    model.bounce = {};
    const auto lamp_at = [&](const Vec3& point) {
        const Vec3 off = rt::minus(point, kLampPlace);
        const float fall = std::max(0.0F, 1.0F - (std::sqrt(rt::dot(off, off)) / kReach));
        return rt::scaled(kLamp, fall * fall);
    };
    std::vector<rt::RelitMesh> meshes(2);
    add_face(&core::at(meshes, 0), {.corner = {-900.0F, 0.0F, 0.0F}, .across = {1800.0F, 0.0F, 0.0F}, .up = {0.0F, 400.0F, 0.0F}},
             kWallSteps * 3);
    add_face(&core::at(meshes, 1), {.corner = {-60.0F, 0.0F, -30.0F}, .across = {120.0F, 0.0F, 0.0F}, .up = {0.0F, 220.0F, 0.0F}},
             2);
    std::vector<rt::RelitVertices> light(meshes.size());
    std::vector<std::vector<Rgbf>> lamps(meshes.size());
    for (std::size_t mesh = 0; mesh < meshes.size(); ++mesh) {
        rt::RelitMesh& made = core::at(meshes, mesh);
        const Rgbf& tint = mesh == 0 ? kWallTint : kDoorTint;
        for (const Vec3& point : made.positions) {
            rt::RelitVertex vertex;
            vertex.used = true;
            vertex.normal = {0.0F, 0.0F, 1.0F};
            vertex.sky = kSkyShare;
            core::at(light, mesh).push_back(vertex);
            const Rgbf lamp = lamp_at(point);
            core::at(lamps, mesh).push_back(lamp);
            Rgbf baked{};
            for (std::size_t ch = 0; ch < baked.size(); ++ch) {
                core::at(baked, ch) = core::at(tint, ch) * ((core::at(model.sky, ch) * kSkyShare) + core::at(lamp, ch));
            }
            made.colours.push_back(to_argb(baked));
        }
    }
    const rt::RelitParams params{.detail = 1.0F};
    rt::decompose_relit(meshes, {}, params, &model, &light);
    // the door's tint against the wall's
    Rgbf door_tint{};
    for (std::size_t vertex = 0; vertex < core::at(light, 1).size(); ++vertex) {
        const rt::RelitVertex& found = core::at(core::at(light, 1), vertex);
        door_tint = rt::plus(door_tint, rt::scaled(found.tint, 1.0F / static_cast<float>(core::at(light, 1).size())));
    }
    Rgbf wall_tint{};
    std::size_t unlit = 0;
    for (std::size_t vertex = 0; vertex < core::at(light, 0).size(); ++vertex) {
        if (luma(core::at(core::at(lamps, 0), vertex)) == 0.0F) {
            wall_tint = rt::plus(wall_tint, core::at(core::at(light, 0), vertex).tint);
            ++unlit;
        }
    }
    wall_tint = rt::scaled(wall_tint, 1.0F / static_cast<float>(std::max<std::size_t>(unlit, 1)));
    const float tint_ratio = luma(door_tint) / std::max(luma(wall_tint), kTiny);
    const float true_ratio = luma(kDoorTint) / luma(kWallTint);
    tally->check(model.across > 0, text::format("the light told across meshes at %zu vertices", model.across));
    // (lighting round A: the door's light told from the wall's own estimate of the lamp - its in-mesh tints, which take
    // part of the pool for colour - within 35%; the residual this replaced, kept beside the tint, held 25%)
    tally->check(std::abs(tint_ratio - true_ratio) < 0.35F * true_ratio,
                 text::format("the door's tint against the wall's %.3f (painted %.3f)", static_cast<double>(tint_ratio),
                              static_cast<double>(true_ratio)));
    // at night: the door's colour over its bake against the wall's beside it (the same lamp, the sky a tenth)
    constexpr float kNightSky = 0.1F;
    const rt::RelitLighting night = lit_by(model, model.toward, 0.0F, kNightSky);
    const auto kept = [&](std::size_t mesh, const Vec3& spot) {
        float best = 1e30F;
        float ratio = 0.0F;
        for (std::size_t vertex = 0; vertex < core::at(meshes, mesh).positions.size(); ++vertex) {
            const Vec3 off = rt::minus(core::at(core::at(meshes, mesh).positions, vertex), spot);
            const float distance = rt::dot(off, off);
            if (distance < best) {
                best = distance;
                const uint32_t baked = core::at(core::at(meshes, mesh).colours, vertex);
                const uint32_t lit = drawn_colour(model, core::at(core::at(light, mesh), vertex), night);
                ratio = luma(rt::colour_light(lit)) / std::max(luma(rt::colour_light(baked)), kTiny);
            }
        }
        return ratio;
    };
    const float door_night = kept(1, {0.0F, 165.0F, -30.0F});
    const float wall_night = kept(0, {100.0F, 165.0F, 0.0F});
    tally->check(std::abs(door_night - wall_night) < 0.3F * wall_night,
                 text::format("at night the door keeps %.0f%% of its bake, the wall beside it %.0f%%",
                              100.0 * static_cast<double>(door_night), 100.0 * static_cast<double>(wall_night)));
}

// (round P10 - objects relit) An object's model at three places, its colours the same at each (the model's own - as
// Boston's globes, lanterns and bollards are, byte for byte, wherever they stand): decomposed at each place by the light
// there (a quarter, half and all of the sky), the places' tints apart by the light (x4) - one tint for the model, its
// colour over the middle place's light (the model coloured as if lit there); the same mesh not an object (model 0 - a
// world mesh, a moving object's) keeps its own; a mesh of the model with other vertices left alone.
void check_object_tints(Tally* tally)
{
    text::print("an object's model at three places (on the processor):\n");
    constexpr Rgbf kTint{0.60F, 0.50F, 0.30F}; // (a yellow globe's paint)
    constexpr std::array<float, 3> kShares{0.25F, 0.5F, 1.0F};
    rt::RelitModel model;
    model.valid = true;
    model.toward = {0.0F, 1.0F, 0.0F};
    model.sun = {};
    model.sky = {1.0F, 1.0F, 1.0F};
    model.bounce = {};
    // the model's colour: its tint under the middle place's sky
    Rgbf baked{};
    for (std::size_t ch = 0; ch < baked.size(); ++ch) {
        core::at(baked, ch) = core::at(kTint, ch) * std::get<1>(kShares);
    }
    const uint32_t colour = to_argb(baked);
    // meshes 0 - 2: the model at its places; 3: the same mesh not an object at the brightest place; 4: the model's mesh
    // with more vertices
    std::vector<rt::RelitMesh> meshes(5);
    std::vector<rt::RelitVertices> light(meshes.size());
    const std::array<float, 5> share_of{std::get<0>(kShares), std::get<1>(kShares), std::get<2>(kShares),
                                        std::get<2>(kShares), std::get<0>(kShares)};
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        rt::RelitMesh& made = core::at(meshes, mi);
        add_face(&made, {.corner = {(400.0F * static_cast<float>(mi)), 0.0F, 0.0F}, .across = {100.0F, 0.0F, 0.0F},
                         .up = {0.0F, 100.0F, 0.0F}},
                 mi == 4 ? 3U : 2U);
        for (std::size_t vi = 0; vi < made.positions.size(); ++vi) {
            rt::RelitVertex vertex;
            vertex.used = true;
            vertex.normal = {0.0F, 0.0F, 1.0F};
            vertex.sky = core::at(share_of, mi);
            core::at(light, mi).push_back(vertex);
            made.colours.push_back(colour);
        }
    }
    const rt::RelitParams params{.detail = 1.0F};
    rt::decompose_relit(meshes, {}, params, &model, &light);
    const auto mean_tint = [&light](std::size_t mi) {
        Rgbf sum{};
        for (const rt::RelitVertex& vertex : core::at(light, mi)) {
            sum = rt::plus(sum, rt::scaled(vertex.tint, 1.0F / static_cast<float>(core::at(light, mi).size())));
        }
        return sum;
    };
    const Rgbf alone = mean_tint(3);
    const Rgbf other = mean_tint(4);
    const Rgbf middle = mean_tint(1);
    constexpr uint64_t kModel = 0x51A7E;
    const std::array<uint64_t, 5> models{kModel, kModel, kModel, 0, kModel};
    const rt::ObjectTints shared = rt::relit_object_tints(models, light);
    bool one = true;
    for (std::size_t mi = 0; mi < 3; ++mi) {
        for (const rt::RelitVertex& vertex : core::at(light, mi)) {
            one = one && std::abs(luma(vertex.tint) - luma(middle)) < 1e-6F;
        }
    }
    tally->check(one && std::abs(luma(middle) - luma(kTint)) < 0.05F * luma(kTint),
                 text::format("the model's tint one at its three places: %.3f %.3f %.3f (painted %.3f %.3f %.3f)",
                              static_cast<double>(std::get<0>(middle)), static_cast<double>(std::get<1>(middle)),
                              static_cast<double>(std::get<2>(middle)), static_cast<double>(std::get<0>(kTint)),
                              static_cast<double>(std::get<1>(kTint)), static_cast<double>(std::get<2>(kTint))));
    tally->check(shared.models == 1 && shared.meshes == 3 && std::abs(shared.spread_median - 4.0F) < 0.4F,
                 text::format("%zu model at %zu places shared; its places' tints apart x%.2f (the light: x4)",
                              shared.models, shared.meshes, static_cast<double>(shared.spread_median)));
    tally->check(std::abs(luma(mean_tint(3)) - luma(alone)) < 1e-6F && std::abs(luma(mean_tint(4)) - luma(other)) < 1e-6F &&
                     luma(alone) < 0.75F * luma(kTint),
                 text::format("not an object, and the model's mesh with other vertices, left alone: %.3f, %.3f",
                              static_cast<double>(luma(mean_tint(3))), static_cast<double>(luma(mean_tint(4)))));
}

// (added by lighting round 4) The fit against a bake whose colours are uneven (each vertex's tint up to 15% off its
// surface's - the bake's own unevenness, painted dirt): the sky and the bounce against the sun as the bake's still.
// An edge's error measured in its light's own units made the bounce - small everywhere - the cheapest term and took the
// light from the sun (Berlin's fit: a fifth of its bake's sun).
void check_uneven_fit(const Scene& scene, Tally* tally)
{
    text::print("the fit over uneven colours (on the processor):\n");
    Level level = make_level();
    constexpr float kUneven = 0.15F;
    for (std::size_t mesh = 0; mesh < level.tints.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(level.tints, mesh).size(); ++vertex) {
            const uint32_t hash = (static_cast<uint32_t>(mesh) * 0x9E3779B9U) ^ (static_cast<uint32_t>(vertex) * 0x85EBCA6BU);
            const float off = (static_cast<float>((hash >> 8U) & 0xFFFFU) / 65535.0F * 2.0F) - 1.0F;
            core::at(core::at(level.tints, mesh), vertex) =
                rt::scaled(core::at(core::at(level.tints, mesh), vertex), 1.0F + (kUneven * off));
        }
    }
    const std::vector<rt::RelitVertices> light = bake(&level, {.toward = scene.sun, .light = kSunLight}, scene.params);
    const rt::RelitModel model = rt::fit_relit_model(level.meshes, light, scene.sun);
    bool parts = model.valid;
    std::string found;
    for (std::size_t channel = 0; channel < kSkyLight.size(); ++channel) {
        const float sun = std::max(core::at(model.sun, channel), kTiny);
        const float sky = core::at(model.sky, channel) / sun;
        const float true_sky = core::at(kSkyLight, channel) / core::at(kSunLight, channel);
        const float bounce = core::at(model.bounce, channel) / sun;
        const float true_bounce = core::at(kBounceWeight, channel) / core::at(kSunLight, channel);
        parts = parts && std::abs(sky - true_sky) < 0.2F * true_sky && std::abs(bounce - true_bounce) < 0.25F * true_bounce;
        found += text::format(" sky over sun %.3f (%.3f), bounce over sun %.3f (%.3f);", static_cast<double>(sky),
                              static_cast<double>(true_sky), static_cast<double>(bounce),
                              static_cast<double>(true_bounce));
    }
    tally->check(parts, "each channel's sky and bounce against its sun within 20% / 25% of the bake's:" + found);
}

// (round relit-misses) A level whose surfaces are green (its tints a green cast, as a park's grass and foliage): the
// model fitted with its light's colours (the sun's and the sky's - physical in the relit bake) keeps them - its sky the
// sky's colour, not the level's - its sky against its sun the bake's in luminance, its bounce one strength in every
// channel; the green goes into the tints.
void check_coloured_fit(const Scene& scene, Tally* tally)
{
    text::print("the fit with its light's colours over a green level (on the processor):\n");
    Level level = make_level();
    constexpr Rgbf kGreenCast{0.75F, 1.2F, 0.7F};
    for (auto& tints : level.tints) {
        for (Rgbf& tint : tints) {
            for (std::size_t ch = 0; ch < tint.size(); ++ch) {
                core::at(tint, ch) *= core::at(kGreenCast, ch);
            }
        }
    }
    const std::vector<rt::RelitVertices> light = bake(&level, {.toward = scene.sun, .light = kSunLight}, scene.params);
    const rt::RelitLightColours colours{.sun = kSunLight, .sky = kSkyLight};
    const rt::RelitModel model = rt::fit_relit_model(level.meshes, light, scene.sun, false, &colours);
    const auto chroma = [](const Rgbf& colour) { return rt::scaled(colour, 1.0F / std::max(luma(colour), kTiny)); };
    const Rgbf sky = chroma(model.sky);
    const Rgbf true_sky = chroma(kSkyLight);
    bool same_colour = model.valid;
    for (std::size_t ch = 0; ch < sky.size(); ++ch) {
        same_colour = same_colour && std::abs(core::at(sky, ch) - core::at(true_sky, ch)) < 0.01F;
    }
    const float ratio = luma(model.sky) / std::max(luma(model.sun), kTiny);
    const float true_ratio = luma(kSkyLight) / luma(kSunLight);
    const bool grey_bounce = std::get<0>(model.bounce) == std::get<1>(model.bounce) &&
                             std::get<1>(model.bounce) == std::get<2>(model.bounce);
    tally->check(same_colour && grey_bounce && std::abs(ratio - true_ratio) < 0.25F * true_ratio,
                 text::format("the sky's colour its own (%.2f %.2f %.2f against %.2f %.2f %.2f), sky over sun %.3f "
                              "(%.3f), one bounce strength (%.3f %.3f %.3f)",
                              static_cast<double>(std::get<0>(sky)), static_cast<double>(std::get<1>(sky)),
                              static_cast<double>(std::get<2>(sky)), static_cast<double>(std::get<0>(true_sky)),
                              static_cast<double>(std::get<1>(true_sky)), static_cast<double>(std::get<2>(true_sky)),
                              static_cast<double>(ratio), static_cast<double>(true_ratio),
                              static_cast<double>(std::get<0>(model.bounce)), static_cast<double>(std::get<1>(model.bounce)),
                              static_cast<double>(std::get<2>(model.bounce))));
}

// (round bounce unit) The bounce's strength from the bake's own measure of it (rt_relit.h kRelitLeastBounceEvidence):
// strips whose sky share K and bounce B rise together along them (B = 0.3 K + 0.05 - the openness both follow, which
// the edges can't split) and strips under cover (K 0, B alone), painted alike (each strip its paint, the same set under
// cover and in the open; 15% unevenness), baked with the sky 0.5 and the bounce 1 - the fit's sky over its bounce the
// bake's. Without the covered strips there is no evidence: the edges' own bounce, as before.
// (round bounce unit 2) ... and with the bake's floor: every vertex's light also a constant A (the artists' ambient) - the
// fit's g, A and sky the bake's, where the median of colour over B (the floor counted as bounce) is far off; and the same
// bake brighter, its colours clamped at 1 where they pass it (the original's byte at 128): the clamped ones as bounds,
// the fit unmoved.
void check_bounce_anchor(Tally* tally)
{
    text::print("the bounce's strength from the vertices only the bounce reaches (on the processor):\n");
    constexpr float kTrueSky = 0.5F;
    constexpr float kTrueBounce = 1.0F;
    constexpr float kTrueFloor = 0.08F;
    constexpr float kBright = 2.2F; // (the clamped bake's exposure: a third of its open vertices past 1)
    constexpr uint32_t kSteps = 12;
    constexpr float kSide = 400.0F;
    constexpr float kUneven = 0.15F;
    constexpr int kStrips = 12;
    struct Bake {
        bool covered = true;
        float floor = 0.0F;
        float exposure = 1.0F;
    };
    std::size_t clamped = 0;
    const auto make = [&](const Bake& bake) {
        std::vector<rt::RelitMesh> meshes;
        std::vector<rt::RelitVertices> light;
        uint32_t state = 1U;
        const auto noise = [&state]() {
            state = (state * 1664525U) + 1013904223U;
            return (static_cast<float>((state >> 8U) & 0xFFFFU) / 65535.0F * 2.0F) - 1.0F;
        };
        clamped = 0;
        for (int index = 0; index < kStrips; ++index) {
            const bool covered = bake.covered && index % 3 == 0;
            const float paint = 0.4F + (0.1F * static_cast<float>(index / 3));
            rt::RelitMesh mesh;
            const float left = static_cast<float>(index) * (kSide + 100.0F);
            add_face(&mesh, {.corner = {left, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}},
                     kSteps);
            mesh.id = kCpuIds + static_cast<rt::MeshId>(index);
            rt::RelitVertices vertices(mesh.positions.size());
            for (std::size_t vi = 0; vi < mesh.positions.size(); ++vi) {
                rt::RelitVertex& vertex = core::at(vertices, vi);
                const float along = (rt::x_of(core::at(mesh.positions, vi)) - left) / kSide;
                vertex.used = true;
                vertex.normal = {0.0F, 1.0F, 0.0F};
                vertex.sky = covered ? 0.0F : 0.1F + (0.8F * along);
                const float bounce = covered ? 0.05F + (0.25F * along) : (0.3F * vertex.sky) + 0.05F;
                vertex.bounce = {bounce, bounce, bounce};
                const float y = bake.exposure * paint * (1.0F + (kUneven * noise())) *
                                ((kTrueSky * vertex.sky) + (kTrueBounce * bounce) + bake.floor);
                clamped += y > 1.0F ? 1 : 0;
                const float shown = std::min(y, 1.0F); // (the original's clamp: 128 in the byte)
                mesh.colours.push_back(to_argb({shown, shown, shown}));
            }
            meshes.push_back(std::move(mesh));
            light.push_back(std::move(vertices));
        }
        const rt::RelitLightColours grey{};
        return rt::fit_relit_model(meshes, light, {0.0F, 1.0F, 0.0F}, true, &grey);
    };
    const rt::RelitModel model = make({});
    const float ratio = luma(model.sky) / std::max(luma(model.bounce), kTiny);
    const float edges = model.bounce_edges > 0.0F && model.daylight_scale > 0.0F
                            ? luma(model.sky) / model.daylight_scale / model.bounce_edges
                            : 0.0F;
    tally->check(model.valid && model.bounce_anchored && std::abs(ratio - kTrueSky) < 0.1F * kTrueSky &&
                     luma(model.floor) < 0.02F * luma(model.bounce),
                 text::format("the sky over the bounce %.3f (the bake's %.3f; the edges' alone %.3f) - the bounce told by "
                              "%zu covered vertices, %.3f; no floor found where the bake has none (%.4f)",
                              static_cast<double>(ratio), static_cast<double>(kTrueSky), static_cast<double>(edges),
                              model.bounce_evidence, static_cast<double>(model.bounce_measured),
                              static_cast<double>(luma(model.floor))));
    const rt::RelitModel open = make({.covered = false});
    tally->check(open.valid && !open.bounce_anchored && open.bounce_evidence == 0,
                 text::format("no covered vertices: the edges' own bounce (%zu of the evidence, %s)", open.bounce_evidence,
                              open.bounce_anchored ? "anchored" : "not anchored"));
    for (const float exposure : {1.0F, kBright}) {
        const rt::RelitModel floored = make({.floor = kTrueFloor, .exposure = exposure});
        const float bounce = luma(floored.bounce);
        const float sky = luma(floored.sky) / std::max(bounce, kTiny);
        const float floor = luma(floored.floor) / std::max(bounce, kTiny);
        tally->check(floored.valid && floored.bounce_anchored && std::abs(sky - kTrueSky) < 0.1F * kTrueSky &&
                         std::abs(floor - kTrueFloor) < 0.2F * kTrueFloor &&
                         floored.bounce_ratio_median > 1.2F * bounce,
                     text::format("with a floor %.2f%s: the fit's sky over its bounce %.3f (the bake's %.3f), its floor "
                                  "over its bounce %.3f (%.3f); the median of colour over B %.3f against the fit's g %.3f "
                                  "(the floor counted as bounce)",
                                  static_cast<double>(kTrueFloor),
                                  exposure > 1.0F ? text::format(", clamped at 1 (%zu vertices)", clamped).c_str() : "",
                                  static_cast<double>(sky), static_cast<double>(kTrueSky), static_cast<double>(floor),
                                  static_cast<double>(kTrueFloor), static_cast<double>(floored.bounce_ratio_median),
                                  static_cast<double>(bounce)));
    }
}

// (added by lighting round 4) The rays meeting casters the bake didn't have (the traced geometry's own: cut-outs, night
// pieces, other meshes): slabs high up the bake never saw throw traced shadows over the ground where the bake is sunlit
// (hiding little of its sky) - more traced borders than the bake's own. Their borders show no step in the bake, and
// they mustn't tell the sun's strength: each channel's sky against its sun still the bake's (told by them, the fit
// took the sun to nothing - Berlin's to a fifth).
void check_unbaked_casters(const Scene& scene, Tally* tally)
{
    text::print("the fit with casters the bake didn't have (on the processor):\n");
    Level level = make_level();
    (void)bake(&level, {.toward = scene.sun, .light = kSunLight}, scene.params);
    std::vector<rt::RelitMesh> traced = level.meshes;
    for (const Vec3& low : {Vec3{-500.0F, 700.0F, -500.0F}, Vec3{100.0F, 700.0F, -300.0F}, Vec3{-300.0F, 700.0F, 300.0F},
                            Vec3{500.0F, 700.0F, 500.0F}, Vec3{900.0F, 700.0F, -100.0F}, Vec3{300.0F, 700.0F, 900.0F}}) {
        rt::RelitMesh wall = box(low, {350.0F, 10.0F, 350.0F});
        wall.id = kCpuIds + static_cast<rt::MeshId>(traced.size());
        traced.push_back(std::move(wall));
    }
    CpuTracer cpu(traced);
    std::vector<rt::RelitVertices> light;
    rt::RelitStats stats;
    rt::trace_relit_light(level.meshes, {}, scene.sun, scene.params, cpu, &light, &stats);
    const rt::RelitModel model = rt::fit_relit_model(level.meshes, light, scene.sun);
    bool parts = model.valid;
    std::string found;
    for (std::size_t channel = 0; channel < kSkyLight.size(); ++channel) {
        const float sun = std::max(core::at(model.sun, channel), kTiny);
        const float sky = core::at(model.sky, channel) / sun;
        const float true_sky = core::at(kSkyLight, channel) / core::at(kSunLight, channel);
        parts = parts && std::abs(sky - true_sky) < 0.2F * true_sky;
        found += text::format(" sky over sun %.3f (%.3f);", static_cast<double>(sky), static_cast<double>(true_sky));
    }
    tally->check(parts, text::format("each channel's sky against its sun within 20%% of the bake's (%zu traced shadow "
                                     "edges, %zu with the bake's step):",
                                     model.shadow_edges, model.shadow_edges_kept) +
                            found);
}

// (the bake's evidence) A level whose meshes the game's geometry passes split at load (smoothing, building relief, the
// water's grid): its made vertices carry their corners' colours blended, not the bake's light - the fit reads the file's
// triangles (RelitMesh::baked_triangles) and finds the same light as on the level unsplit. Read from every triangle,
// Boston's and Barcelona's relief and water grids took their sun (the fit 1.0000 x worse without it).
void check_made_vertices(const Scene& scene, Tally* tally)
{
    text::print("the fit over a level split at load (on the processor):\n");
    Level level = make_level();
    (void)bake(&level, {.toward = scene.sun, .light = kSunLight}, scene.params);
    std::vector<rt::RelitMesh> split = level.meshes;
    for (rt::RelitMesh& mesh : split) {
        const auto originals = static_cast<uint32_t>(mesh.positions.size());
        std::vector<std::array<uint32_t, 3>> into;
        std::vector<std::pair<uint64_t, uint32_t>> middles; // (an edge's corners -> its made vertex)
        const auto middle = [&](uint32_t one, uint32_t two) {
            const uint64_t key = (static_cast<uint64_t>(std::min(one, two)) << 32U) | std::max(one, two);
            for (const auto& [edge, made] : middles) {
                if (edge == key) {
                    return made;
                }
            }
            const auto made = static_cast<uint32_t>(mesh.positions.size());
            mesh.positions.push_back(rt::scaled(rt::plus(core::at(mesh.positions, one), core::at(mesh.positions, two)), 0.5F));
            const uint32_t pa = core::at(mesh.colours, one);
            const uint32_t pb = core::at(mesh.colours, two);
            uint32_t blended = 0;
            for (uint32_t shift = 0; shift < 32U; shift += 8U) {
                blended |= ((((pa >> shift) & 0xFFU) + ((pb >> shift) & 0xFFU)) / 2U) << shift;
            }
            mesh.colours.push_back(blended);
            middles.emplace_back(key, made);
            return made;
        };
        for (const auto& [pa, pb, pc] : mesh.triangles) {
            if (pa == pb || pb == pc || pc == pa) {
                into.push_back({pa, pb, pc});
                continue;
            }
            const uint32_t ab = middle(pa, pb);
            const uint32_t bc = middle(pb, pc);
            const uint32_t ca = middle(pc, pa);
            into.push_back({pa, ab, ca});
            into.push_back({ab, pb, bc});
            into.push_back({ca, bc, pc});
            into.push_back({ab, bc, ca});
        }
        mesh.baked_triangles = mesh.triangles;
        mesh.baked_vertices = originals;
        mesh.triangles = std::move(into);
    }
    const auto fit_of = [&](std::span<const rt::RelitMesh> meshes) {
        CpuTracer cpu(meshes);
        std::vector<rt::RelitVertices> light;
        rt::RelitStats stats;
        rt::trace_relit_light(meshes, {}, scene.sun, scene.params, cpu, &light, &stats);
        return rt::fit_relit_model(meshes, light, scene.sun);
    };
    const rt::RelitModel whole = fit_of(level.meshes);
    const rt::RelitModel made = fit_of(split);
    std::vector<rt::RelitMesh> unmarked = split;
    for (rt::RelitMesh& mesh : unmarked) {
        mesh.baked_triangles.clear();
        mesh.baked_vertices = 0;
    }
    const rt::RelitModel blind = fit_of(unmarked);
    bool same = whole.valid && made.valid;
    for (std::size_t channel = 0; channel < kSkyLight.size(); ++channel) {
        same = same && std::abs(core::at(made.sun, channel) - core::at(whole.sun, channel)) <= 0.05F * core::at(whole.sun, channel) &&
               std::abs(core::at(made.sky, channel) - core::at(whole.sky, channel)) <= 0.05F * core::at(whole.sky, channel);
    }
    tally->check(same && std::abs(made.sun_needed - whole.sun_needed) < 0.15F * whole.sun_needed,
                 text::format("split, the fit reads the file's triangles: sun %.3f %.3f %.3f sky %.3f %.3f %.3f, the fit "
                              "%.4f x worse without the sun - unsplit %.3f %.3f %.3f / %.3f %.3f %.3f, %.4f (every "
                              "triangle read: sun %.3f, %.4f)",
                              static_cast<double>(std::get<0>(made.sun)), static_cast<double>(std::get<1>(made.sun)),
                              static_cast<double>(std::get<2>(made.sun)), static_cast<double>(std::get<0>(made.sky)),
                              static_cast<double>(std::get<1>(made.sky)), static_cast<double>(std::get<2>(made.sky)),
                              static_cast<double>(made.sun_needed), static_cast<double>(std::get<0>(whole.sun)),
                              static_cast<double>(std::get<1>(whole.sun)), static_cast<double>(std::get<2>(whole.sun)),
                              static_cast<double>(std::get<0>(whole.sky)), static_cast<double>(std::get<1>(whole.sky)),
                              static_cast<double>(std::get<2>(whole.sky)), static_cast<double>(whole.sun_needed),
                              static_cast<double>(std::get<1>(blind.sun)), static_cast<double>(blind.sun_needed)));
}

// --- (the offline relit data - engine/gfx/relit_data.h) the lamps' term, the data file -------------------------------

// 6. the lamps' term: a lamp the lamps pass would shine, its light traced (trace_relit_lamps) and put into a copy of the
// level's bake as tint x its true intensity x its geometry; the list gives it another intensity (its found brightness);
// (lighting round A2) the solve recovers the true intensity from the bake (solve_relit_lamps) and the lamp's light ends
// as the lamps' term - the tints the known ones there too, not the lamp's light hidden in them.
constexpr Vec3 kTermLampAt{800.0F, 120.0F, -700.0F};
constexpr Rgbf kTermLampLight{1.2F, 1.0F, 0.8F};
constexpr float kTermLampCore = 250.0F;
constexpr float kTermLampReach = 1000.0F;
constexpr float kTermLampC = 0.8F;        // the true intensity over the listed one
constexpr float kTermLit = 0.1F;          // a vertex the lamp lights this much (luma of L) counted
constexpr float kTermCSlack = 0.15F;      // the solved intensity within this share of the true one
constexpr float kTermTintSlack = 0.1F;    // the lamp-lit vertices' tints within this share of the known ones ...
constexpr double kTermTintShare = 0.8;    // ... at this share of them
constexpr float kTermOwnShare = 0.7F;     // the lamps' term at least this share of their own light
void check_lamp_term(const Scene& scene, const std::vector<rt::RelitVertices>& traced, rt::RayTracing& backend,
                     Tally* tally)
{
    std::vector<rt::RelitLamp> lamps{
        {.position = kTermLampAt, .size = 0.0F, .light = kTermLampLight, .core = kTermLampCore, .reach = kTermLampReach}};
    std::vector<rt::RelitVertices> light = traced;
    rt::RelitStats stats;
    rt::RelitLampLinks links;
    rt::trace_relit_lamps(scene.level.meshes, {}, lamps, backend, &light, &stats, &links);
    Level lit = scene.level;
    std::size_t reached = 0;
    std::size_t behind = 0;
    for (std::size_t mesh = 0; mesh < lit.meshes.size(); ++mesh) {
        rt::RelitMesh& one = core::at(lit.meshes, mesh);
        for (std::size_t vertex = 0; vertex < one.colours.size() && vertex < core::at(light, mesh).size(); ++vertex) {
            const rt::RelitVertex& found = core::at(core::at(light, mesh), vertex);
            reached += luma(found.lamp) > kTermLit ? 1 : 0;
            // (a face turned from the lamp: none)
            const Vec3 toward = rt::minus(kTermLampAt, core::at(one.positions, vertex));
            behind += found.used && rt::dot(found.normal, toward) < 0.0F && luma(found.lamp) > 0.0F ? 1 : 0;
            const Rgbf added = rt::scaled(times_rgb(core::at(core::at(lit.tints, mesh), vertex), found.lamp), kTermLampC);
            core::at(one.colours, vertex) = to_argb(rt::plus(rt::colour_light(core::at(one.colours, vertex)), added));
        }
    }
    tally->check(reached >= 20 && behind == 0,
                 text::format("the lamps' light traced: %zu vertices lit by the lamp, %zu turned from it lit (%zu rays)",
                              reached, behind, stats.rays));
    rt::RelitModel model = rt::fit_relit_model(lit.meshes, light, scene.sun);
    rt::solve_relit_lamps(lit.meshes, light, links, lamps, &model);
    // the fit's scale (its sky against the bake's) carries over to the lamp: the intensity in the fit's units
    bool c_close = model.valid && model.lamps_solved == 1 && lamps.front().solved;
    std::array<float, 3> wanted{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float units = core::at(model.sky, ch) / core::at(kSkyLight, ch);
        core::at(wanted, ch) = kTermLampC * core::at(kTermLampLight, ch) * units;
        c_close = c_close && std::abs(core::at(lamps.front().light, ch) - core::at(wanted, ch)) <=
                                 kTermCSlack * core::at(wanted, ch);
    }
    tally->check(c_close, text::format("the lamp's intensity solved from the bake: %.3f %.3f %.3f (true %.3f %.3f %.3f; "
                                       "listed %.2f %.2f %.2f; %zu edges)",
                                       static_cast<double>(std::get<0>(lamps.front().light)),
                                       static_cast<double>(std::get<1>(lamps.front().light)),
                                       static_cast<double>(std::get<2>(lamps.front().light)),
                                       static_cast<double>(std::get<0>(wanted)), static_cast<double>(std::get<1>(wanted)),
                                       static_cast<double>(std::get<2>(wanted)),
                                       static_cast<double>(std::get<0>(kTermLampLight)),
                                       static_cast<double>(std::get<1>(kTermLampLight)),
                                       static_cast<double>(std::get<2>(kTermLampLight)), core::at(model.lamp_votes, 1)));
    rt::decompose_relit(lit.meshes, {}, scene.params, &model, &light);
    // the tints over the factor per channel the colours can't tell (the vertices the lamp doesn't light)
    Rgbf factor{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        std::vector<float> factors;
        for (std::size_t mesh = 0; mesh < lit.meshes.size(); ++mesh) {
            for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
                const rt::RelitVertex& found = core::at(core::at(light, mesh), vertex);
                if (found.used && luma(found.lamp) == 0.0F && luma(core::at(core::at(lit.lamps, mesh), vertex)) == 0.0F) {
                    factors.push_back(core::at(found.tint, ch) / core::at(core::at(core::at(lit.tints, mesh), vertex), ch));
                }
            }
        }
        const auto middle = factors.begin() + static_cast<std::ptrdiff_t>(factors.size() / 2);
        std::ranges::nth_element(factors, middle);
        core::at(factor, ch) = factors.empty() ? 1.0F : *middle;
    }
    std::size_t counted = 0;
    std::size_t close = 0;
    double term = 0.0;
    double own = 0.0;
    for (std::size_t mesh = 0; mesh < lit.meshes.size(); ++mesh) {
        for (std::size_t vertex = 0; vertex < core::at(light, mesh).size(); ++vertex) {
            const rt::RelitVertex& found = core::at(core::at(light, mesh), vertex);
            if (!found.used || luma(found.lamp) <= kTermLit || luma(core::at(core::at(lit.lamps, mesh), vertex)) > 0.0F) {
                continue;
            }
            ++counted;
            bool within = true;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                const float known = core::at(core::at(core::at(lit.tints, mesh), vertex), ch) * core::at(factor, ch);
                within = within && std::abs(core::at(found.tint, ch) - known) <= kTermTintSlack * known;
            }
            close += within ? 1 : 0;
            term += luma(times_rgb(found.tint, times_rgb(model.lamps, found.lamp)));
            own += luma(times_rgb(found.tint, times_rgb(model.lamps, found.lamp)));
        }
    }
    tally->check(counted > 0 && share(close, counted) >= kTermTintShare,
                 text::format("the lamp-lit vertices' tints the known ones within 10%% at %zu of %zu (the lamp not in "
                              "the tints)",
                              close, counted));
    tally->check(own > 0.0 && term >= kTermOwnShare * own,
                 text::format("their lamp light the lamps' term: %.0f%% of their own light", 100.0 * term / std::max(own, kTinyDouble)));
}

// 6b. (lighting round A3 - indoor ceiling lights) A closed hall (no sky: K 0) lit by a ceiling light drawn in a texture
// (a textured candidate: a panel facing down) over a floor of one colour (the walls another), its "bake" tint x (the lamp's true light +
// an even bounce); a second candidate on the ceiling (white paint: its light not in the bake). The solve finds the panel
// lit, its intensity the true one; the paint no lamp; the panel's switch "always on" (its surfaces see no sky).
void check_ceiling_panel(Tally* tally)
{
    constexpr float kSide = 600.0F;
    constexpr float kHeight = 160.0F;
    constexpr Rgbf kTrue{1.6F, 1.5F, 1.3F};
    constexpr Rgbf kListed{0.9F, 0.9F, 0.85F};
    constexpr float kBounce = 0.25F;
    constexpr Rgbf kTintA{0.8F, 0.7F, 0.6F};
    constexpr Rgbf kTintB{0.3F, 0.3F, 0.35F};
    rt::RelitMesh hall;
    const std::array<Face, 6> faces{{
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {kSide, 0.0F, kSide}, .across = {0.0F, 0.0F, -kSide}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {kSide, 0.0F, 0.0F}, .across = {-kSide, 0.0F, 0.0F}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {0.0F, 0.0F, kSide}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {0.0F, kHeight, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {kSide, 0.0F, 0.0F}},
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}},
    }};
    constexpr uint32_t kHallSteps = 16;
    for (const Face& face : faces) {
        add_face(&hall, face, kHallSteps);
    }
    hall.normals.assign(hall.positions.size(), Vec3{});
    for (auto& triangle : hall.triangles) {
        std::swap(std::get<1>(triangle), std::get<2>(triangle));
        const auto& [a, b, c] = triangle;
        const Vec3 inward = unit(rt::cross(rt::minus(core::at(hall.positions, b), core::at(hall.positions, a)),
                                           rt::minus(core::at(hall.positions, c), core::at(hall.positions, a))));
        for (const uint32_t corner : triangle) {
            core::at(hall.normals, corner) = inward;
        }
    }
    hall.id = kCpuIds + 2;
    std::vector<rt::RelitMesh> meshes{hall};
    CpuTracer cpu(meshes);
    std::vector<rt::RelitVertices> light(1);
    rt::relit_normals(meshes.front(), 1.0F, &light.front());
    for (rt::RelitVertex& vertex : light.front()) {
        vertex.bounce = {kBounce, kBounce, kBounce};
    }
    std::vector<rt::RelitLamp> lamps{
        {.position = {kSide * 0.5F, kHeight - 1.0F, kSide * 0.5F}, .size = 2.0F, .light = kListed, .core = 120.0F,
         .reach = 900.0F, .shape = rt::EmitterShape::kPanel, .axis = {0.0F, -1.0F, 0.0F},
         .kind = rt::EmitterKind::kTextured},
        {.position = {kSide * 0.15F, kHeight - 1.0F, kSide * 0.8F}, .size = 2.0F, .light = kListed, .core = 120.0F,
         .reach = 900.0F, .shape = rt::EmitterShape::kPanel, .axis = {0.0F, -1.0F, 0.0F},
         .kind = rt::EmitterKind::kTextured}};
    rt::RelitStats stats;
    rt::RelitLampLinks links;
    rt::trace_relit_lamps(meshes, {}, lamps, cpu, &light, &stats, &links);
    // the bake: tint x (the panel's true light x its geometry + the bounce); the paint's light none
    rt::RelitMesh& baked = meshes.front();
    baked.colours.assign(baked.positions.size(), 0U);
    const rt::RelitMeshLinks& here = links.front();
    for (std::size_t vi = 0; vi < baked.positions.size(); ++vi) {
        Rgbf lamp{};
        for (uint32_t k = core::at(here.first, vi); k < core::at(here.first, vi + 1); ++k) {
            const rt::RelitLampLink& link = core::at(here.links, k);
            if (link.lamp == 0) {
                lamp = rt::plus(lamp, rt::scaled(kTrue, link.weight));
            }
        }
        // (the floor one colour, the walls and ceiling another: an edge shares its surface's colour)
        const bool floor = rt::y_of(core::at(baked.positions, vi)) <= 0.0F && rt::y_of(core::at(light.front(), vi).normal) > 0.5F;
        const Rgbf tint = floor ? kTintA : kTintB;
        core::at(baked.colours, vi) = to_argb(times_rgb(tint, rt::plus(lamp, {kBounce, kBounce, kBounce})));
    }
    rt::RelitModel model;
    model.valid = true;
    model.sunless = true;
    model.bounce = {1.0F, 1.0F, 1.0F};
    model.error = 0.05F;
    rt::solve_relit_lamps(meshes, light, links, lamps, &model);
    bool close = lamps.at(0).solved;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        close = close && std::abs(core::at(lamps.at(0).light, ch) - core::at(kTrue, ch)) <= 0.15F * core::at(kTrue, ch);
    }
    tally->check(close, text::format("an indoor ceiling panel drawn in a texture (a candidate) found lit by the bake, its "
                                     "intensity solved %.3f %.3f %.3f (true %.2f %.2f %.2f; %zu rays; told dark %zu, "
                                     "implausible %zu, noise %.3f)",
                                     static_cast<double>(std::get<0>(lamps.at(0).light)),
                                     static_cast<double>(std::get<1>(lamps.at(0).light)),
                                     static_cast<double>(std::get<2>(lamps.at(0).light)),
                                     static_cast<double>(std::get<0>(kTrue)), static_cast<double>(std::get<1>(kTrue)),
                                     static_cast<double>(std::get<2>(kTrue)), stats.rays, model.lamps_dark,
                                     model.lamps_implausible, static_cast<double>(model.lamp_noise)));
    tally->check(!lamps.at(1).solved && lamps.at(1).light == Rgbf{},
                 text::format("a bright texture whose light the bake doesn't show: no lamp (brightness alone is no "
                              "evidence) - %s, %.4f; %zu told by the light's level",
                              lamps.at(1).solved ? "told" : "not told", static_cast<double>(std::get<1>(lamps.at(1).light)),
                              model.lamps_by_level));
    rt::relit_lamp_switches(light, links, lamps, rt::unit_illuminance());
    tally->check(lamps.at(0).switch_sky >= rt::kLampAlwaysOn && rt::lamp_on(lamps.at(0).switch_sky, 1.0F, 0.0F) == 1.0F,
                 "the indoor panel's switch: its surfaces see no sky - on at noon as at night");
    // the same lamp outdoors (its surfaces see half the sky): a photocell's switch - the open sky at which the daylight
    // round it is kPhotocellLux; off under the reference day, on under a quarter of the switch
    for (rt::RelitVertex& vertex : light.front()) {
        vertex.sky = 0.5F;
    }
    rt::relit_lamp_switches(light, links, lamps, rt::unit_illuminance());
    const float outdoor = lamps.at(0).switch_sky;
    const double wanted = static_cast<double>(rt::kPhotocellLux) / rt::unit_illuminance() / 0.5;
    tally->check(std::abs(static_cast<double>(outdoor) - wanted) <= 1e-3 * wanted &&
                     rt::lamp_on(outdoor, 1.0F, 0.0F) == 0.0F && rt::lamp_on(outdoor, outdoor * 0.25F, 0.0F) == 1.0F,
                 text::format("a lamp outdoors: a photocell's switch at %.5f of the reference day's open sky (%.0f lux of "
                              "daylight round it) - off by day, on at dusk",
                              static_cast<double>(outdoor), static_cast<double>(rt::kPhotocellLux)));
}

// 6c. (round U0b LIGHT COLOUR - rt_relit.h RelitLampEvidence) A lamp's colour from the bake's light where it shines. A
// closed hall (no sky) lit by two ceiling lamps whose pools overlap - a warm one the edges told (3 000 K) and a cool one
// they didn't (5 600 K: lit in the bake, its level unknown) - over an even neutral bounce, the floor and walls painted
// two neutral greys; the "bake" paint x (each lamp's light x its geometry + the bounce - their light mixed). Each lamp's
// hue comes back at
// its own colour temperature - the overlap separated - from the bake alone; and with the floor painted a warm colour (a
// surface's tint in the hue), the error that leaves.
void check_lamp_evidence(Tally* tally)
{
    constexpr float kSide = 600.0F;
    constexpr float kHeight = 160.0F;
    constexpr float kBounce = 0.12F;
    constexpr std::array<float, 2> kKelvin{3000.0F, 5600.0F};
    constexpr std::array<float, 2> kLuma{0.9F, 0.7F};
    rt::RelitMesh hall;
    const std::array<Face, 6> faces{{
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {kSide, 0.0F, kSide}, .across = {0.0F, 0.0F, -kSide}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {kSide, 0.0F, 0.0F}, .across = {-kSide, 0.0F, 0.0F}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {0.0F, 0.0F, kSide}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {0.0F, kHeight, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {kSide, 0.0F, 0.0F}},
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}},
    }};
    constexpr uint32_t kHallSteps = 16;
    for (const Face& face : faces) {
        add_face(&hall, face, kHallSteps);
    }
    hall.normals.assign(hall.positions.size(), Vec3{});
    for (auto& triangle : hall.triangles) {
        std::swap(std::get<1>(triangle), std::get<2>(triangle));
        const auto& [a, b, c] = triangle;
        const Vec3 inward = unit(rt::cross(rt::minus(core::at(hall.positions, b), core::at(hall.positions, a)),
                                           rt::minus(core::at(hall.positions, c), core::at(hall.positions, a))));
        for (const uint32_t corner : triangle) {
            core::at(hall.normals, corner) = inward;
        }
    }
    hall.id = kCpuIds + 3;
    std::vector<rt::RelitMesh> meshes{hall};
    CpuTracer cpu(meshes);
    std::vector<rt::RelitVertices> light(1);
    rt::relit_normals(meshes.front(), 1.0F, &light.front());
    for (rt::RelitVertex& vertex : light.front()) {
        vertex.bounce = {kBounce, kBounce, kBounce};
    }
    std::array<Rgbf, 2> truth{};
    std::vector<rt::RelitLamp> lamps;
    for (std::size_t k = 0; k < 2; ++k) {
        const Rgbf hue = rt::blackbody_colour(core::at(kKelvin, k)); // (luma 1 - Rec. 709)
        core::at(truth, k) = rt::scaled(hue, core::at(kLuma, k));
        lamps.push_back({.position = {kSide * (k == 0 ? 0.35F : 0.6F), kHeight - 1.0F, kSide * 0.5F},
                         .size = 2.0F,
                         .light = core::at(truth, k),
                         .core = 120.0F,
                         .reach = 900.0F,
                         .shape = rt::EmitterShape::kPanel,
                         .axis = {0.0F, -1.0F, 0.0F},
                         .kind = rt::EmitterKind::kGlow});
    }
    rt::RelitStats stats;
    rt::RelitLampLinks links;
    rt::trace_relit_lamps(meshes, {}, lamps, cpu, &light, &stats, &links);
    // the bounce: the lamps' light reflected - near where it lands (a share of the direct light there: `local`), or
    // spread evenly over the hall (their mix everywhere - the case the attribution can't take apart)
    const Rgbf even = rt::scaled(rt::plus(truth[0], truth[1]), kBounce / (kLuma[0] + kLuma[1]));
    constexpr float kLocalBounce = 0.4F;
    const auto bake = [&](const Rgbf& floor_paint, bool local) {
        rt::RelitMesh& baked = meshes.front();
        baked.colours.assign(baked.positions.size(), 0U);
        const rt::RelitMeshLinks& here = links.front();
        for (std::size_t vi = 0; vi < baked.positions.size(); ++vi) {
            Rgbf lamp{};
            for (uint32_t k = core::at(here.first, vi); k < core::at(here.first, vi + 1); ++k) {
                const rt::RelitLampLink& link = core::at(here.links, k);
                lamp = rt::plus(lamp, rt::scaled(core::at(truth, link.lamp), link.weight));
            }
            lamp = local ? rt::scaled(lamp, 1.0F + kLocalBounce) : rt::plus(lamp, even);
            const bool floor = rt::y_of(core::at(baked.positions, vi)) <= 0.0F &&
                               rt::y_of(core::at(light.front(), vi).normal) > 0.5F;
            core::at(baked.colours, vi) = to_argb(times_rgb(floor ? floor_paint : Rgbf{0.35F, 0.35F, 0.35F}, lamp));
        }
    };
    rt::RelitModel model;
    model.valid = true;
    model.sunless = true;
    model.bounce = {1.0F, 1.0F, 1.0F};
    model.level_tint = 0.4F;
    // (as the solve leaves them: the warm lamp told by its edges, its light in the bake's colours - here its truth x the
    // paint's level; the cool one lit in the bake, not told)
    lamps.at(0).solved = true;
    lamps.at(1).solved = false;
    lamps.at(1).light = {};
    const std::vector<rt::RelitLampTold> told{rt::RelitLampTold::kSolved, rt::RelitLampTold::kNoEdges};
    for (const int variant : {0, 1, 2}) {
        const bool painted = variant == 1;
        const bool local = variant != 2;
        bake(painted ? Rgbf{0.55F, 0.45F, 0.33F} : Rgbf{0.45F, 0.45F, 0.45F}, local);
        rt::LampEvidenceReport report;
        const std::vector<rt::RelitLampEvidence> evidence =
            rt::relit_lamp_evidence(meshes, light, links, lamps, model, told, &report);
        std::array<float, 2> kelvin{};
        for (std::size_t k = 0; k < 2; ++k) {
            core::at(kelvin, k) = core::at(evidence, k).vertices >= rt::kLampEvidenceVertices
                                      ? rt::colour_kelvin(core::at(evidence, k).hue)
                                      : 0.0F;
        }
        // (a CCT step of ~100 K is a just-noticeable white-point change at 3 000 K, ~300 K at 5 600 K - 6 mired)
        const auto mired_apart = [](float got, float want) {
            return got > 0.0F ? std::abs((1.0e6F / got) - (1.0e6F / want)) : 1.0e6F;
        };
        const float apart0 = mired_apart(kelvin[0], kKelvin[0]);
        const float apart1 = mired_apart(kelvin[1], kKelvin[1]);
        const std::string line = text::format(
            "(round U0b) two overlapping ceiling lamps' colours from the bake's light where they shine%s: the told one "
            "%.0f K (true %.0f, %.1f mired off, %.0f vertices' worth), the untold one %.0f K (true %.0f, %.1f mired off, "
            "%.0f); %zu told over %zu vertices",
            painted ? " - the floor painted warm" : !local ? " - their bounce spread evenly over the hall" : "",
            static_cast<double>(kelvin[0]), static_cast<double>(kKelvin[0]),
            static_cast<double>(apart0), static_cast<double>(evidence[0].vertices), static_cast<double>(kelvin[1]),
            static_cast<double>(kKelvin[1]), static_cast<double>(apart1), static_cast<double>(evidence[1].vertices),
            report.told, report.vertices);
        // (neutral paint, the bounce where the light lands: within 6 mired - half ANSI C78.377's step between its nominal
        // whites at 3 000 K; reported: the warm floor - a surface's own tint is in the bake's hue -, and an even bounce -
        // the lamps' mix everywhere, which their shares give to each in part: the two pulled toward each other)
        tally->check(variant != 0 || (report.told == 2 && apart0 <= 6.0F && apart1 <= 6.0F), line);
    }
    // a lamp off at the bake's time: no evidence
    {
        bake({0.45F, 0.45F, 0.45F}, true);
        const std::vector<rt::RelitLampTold> off{rt::RelitLampTold::kSolved, rt::RelitLampTold::kOffInBake};
        const std::vector<rt::RelitLampEvidence> evidence = rt::relit_lamp_evidence(meshes, light, links, lamps, model, off);
        tally->check(evidence.at(1).vertices == 0.0F && evidence.at(0).vertices >= rt::kLampEvidenceVertices,
                     "(round U0b) a lamp off at the bake's time has no evidence (its light isn't in the bake)");
    }
}

// 7. the data file: the level's light and model written and read back - the colours relit from what was read the
// same; the half floats; a level whose meshes changed tells by its content key
void check_data_file(const Scene& scene, const rt::RelitModel& model, const std::vector<rt::RelitVertices>& light,
                     Tally* tally)
{
    rt::RelitLevelData data;
    data.scene = 0x12345678U;
    data.verdict = rt::RelitVerdict::kRelit;
    data.model = model;
    data.facing = rt::relit_facing(scene.level.meshes);
    data.sun.found = true;
    data.sun.toward = scene.sun;
    data.sun.confidence = 0.5F;
    data.lamp_list = {{.position = {1.0F, 2.0F, 3.0F}, .size = 4.0F, .light = {0.5F, 0.4F, 0.3F}, .core = 6.0F,
                       .reach = 200.0F}};
    data.lamps = 1;
    std::vector<uint64_t> contents;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        const uint64_t content = rt::relit_mesh_content(core::at(scene.level.meshes, mesh));
        contents.push_back(content);
        data.meshes.push_back({.content = content, .vertices = core::at(light, mesh)});
    }
    data.content = rt::relit_level_content(contents);
    const std::string bytes = rt::write_relit_data(data);
    rt::RelitLevelData read;
    std::string why;
    const bool ok = rt::read_relit_data(bytes, &read, &why);
    tally->check(ok && read.scene == data.scene && read.content == data.content && read.meshes.size() == data.meshes.size() &&
                     read.model.lamps == model.lamps && read.model.sunless == model.sunless &&
                     read.lamp_list.size() == 1 && read.lamp_list.front().reach == 200.0F,
                 text::format("the data file read back (%zu bytes)%s", bytes.size(), ok ? "" : (": " + why).c_str()));
    std::string cut_why;
    rt::RelitLevelData cut;
    const bool refused = !rt::read_relit_data(std::string_view(bytes).substr(0, bytes.size() / 2), &cut, &cut_why);
    tally->check(refused && !cut_why.empty(), "a file cut short refused (" + cut_why + ")");
    // (round S2) a file made with another sun's size - the bake's 1.5-degree sun before round S - or by another version
    // is out of date: refused, and its head says so (the game: "run relit_bake")
    {
        constexpr std::size_t kVersionAt = sizeof(uint32_t);
        constexpr std::size_t kSunRadiusAt = 2 * sizeof(uint32_t);
        constexpr float kOldSunRadius = 1.5F;
        std::string old_sun = bytes;
        std::memcpy(&old_sun.at(kSunRadiusAt), &kOldSunRadius, sizeof(float));
        std::string old_version = bytes;
        const uint32_t before = rt::kRelitDataOldestRead - 1; // (the newest version no longer read)
        std::memcpy(&old_version.at(kVersionAt), &before, sizeof(uint32_t));
        rt::RelitLevelData stale;
        std::string sun_why;
        std::string version_why;
        const bool sun_refused = !rt::read_relit_data(old_sun, &stale, &sun_why);
        const bool version_refused = !rt::read_relit_data(old_version, &stale, &version_why);
        rt::RelitLevelHead head_now;
        rt::RelitLevelHead head_sun;
        rt::RelitLevelHead head_version;
        const bool heads = rt::read_relit_head(bytes, &head_now) && rt::read_relit_head(old_sun, &head_sun) &&
                           rt::read_relit_head(old_version, &head_version);
        tally->check(sun_refused && version_refused && heads && !head_now.stale && head_sun.stale &&
                         head_version.stale && !rt::relit_data_stale(bytes) && rt::relit_data_stale(old_sun) &&
                         rt::relit_data_stale(old_version),
                     "an older bake's data out of date: made with a 1.5-degree sun (" + sun_why + "), or by version " +
                         std::to_string(before) + " (" + version_why + ")");
    }
    const rt::RelitLighting lighting = lit_by(model, scene.sun);
    std::size_t total = 0;
    std::size_t same = 0;
    for (std::size_t mesh = 0; ok && mesh < scene.level.meshes.size(); ++mesh) {
        const rt::RelitMesh& one = core::at(scene.level.meshes, mesh);
        rt::RelitVertices again;
        rt::relit_normals(one, read.facing, &again);
        const rt::RelitVertices& stored = core::at(read.meshes, mesh).vertices;
        for (std::size_t vertex = 0; vertex < again.size() && vertex < stored.size(); ++vertex) {
            rt::RelitVertex& v = core::at(again, vertex);
            const rt::RelitVertex& s = core::at(stored, vertex);
            v.sun = s.sun_baked;
            v.sun_baked = s.sun_baked;
            v.sky = s.sky;
            v.bounce = s.bounce;
            v.tint = s.tint;
            v.lamp = s.lamp;
            if (!v.used) {
                continue;
            }
            rt::RelitVertex analysed = core::at(core::at(light, mesh), vertex);
            analysed.sun = analysed.sun_baked; // (the file keeps the sun toward the bake's: the light's own time)
            ++total;
            same += channel_difference(drawn_colour(read.model, v, lighting),
                                       drawn_colour(model, analysed, lighting)) <= 1
                        ? 1
                        : 0;
        }
    }
    tally->check(total > 0 && share(same, total) >= 0.995,
                 text::format("relit from the file: within a byte of the analysis's colours at %zu of %zu vertices", same,
                              total));
    bool halves = true;
    for (const float value : {0.0F, 1.0F, -2.0F, 0.333F, 1.999F, 65504.0F, 6.1e-5F, 3.0e-7F}) {
        const float back = rt::from_half(rt::to_half(value));
        halves = halves && std::abs(back - value) <= std::max(std::abs(value) * 1e-3F, 6e-8F);
    }
    halves = halves && rt::from_half(rt::to_half(1e9F)) == 65504.0F;
    tally->check(halves, "half floats: round trips within their precision, out of range held at the largest");
    rt::RelitMesh moved = core::at(scene.level.meshes, kPillar);
    core::at(moved.positions, 0) = rt::plus(core::at(moved.positions, 0), Vec3{0.0F, 1.0F, 0.0F});
    tally->check(rt::relit_mesh_content(moved) != rt::relit_mesh_content(core::at(scene.level.meshes, kPillar)),
                 "a mesh moved by a unit: another content (its data no longer matches)");
}

// (round L - a physical light store, lamps by physics; on the processor)
//   - the store's words round-trip physical light from 1e-4 to 1e5 cd/m^2 (RGB9E5, light_store.h);
//   - a pre-exposure change rewrites nothing: the same physical lighting at two pre-exposures makes the same words, and
//     what is shown (the store x the pre-exposure, the meter dividing it out) is the same picture;
//   - a lamp the bake can't tell (no edges; off in the bake) gets its kind's flux from its geometry, pi L A;
//   - an implausible solve (860 000 lm from a 0.1 m^2 lens) falls back to the model;
//   - a saturated glow (a magenta card) is a neon tube with a neon's flux, in its own colour;
//   - a lamp head's luminance in the frame is the model's: the emission word x the pre-exposure over it, in cd/m^2.
void check_round_l(Tally* tally)
{
    const double unit_lux = rt::unit_illuminance();
    const float unit_cd = static_cast<float>(unit_lux / 3.14159265358979);
    // the store's range
    bool round_trip = true;
    float worst = 0.0F;
    for (double cd = 1e-4; cd <= 1.0001e5; cd *= 1.7) {
        const float y = static_cast<float>(cd) / unit_cd;
        const std::array<float, 3> light{y, 0.5F * y, 0.25F * y};
        const std::array<float, 3> back = rt::stored_light(rt::store_light(light));
        for (std::size_t ch = 0; ch < 3; ++ch) {
            const float error = std::abs(core::at(back, ch) - core::at(light, ch)) / y; // (of the brightest channel)
            worst = std::max(worst, error);
            round_trip = round_trip && error <= 0.01F;
        }
    }
    tally->check(round_trip && rt::stored_light(rt::store_light({0.0F, 0.0F, 0.0F})) == std::array<float, 3>{} &&
                     rt::stored_light(rt::store_light({1e9F, 0.0F, 0.0F}))[0] > 60.0F,
                 text::format("the light store round-trips 1e-4 - 1e5 cd/m^2 within %.3f%% of the brightest channel; 0 "
                              "stays 0, too bright held at the format's most",
                              100.0 * static_cast<double>(worst)));
    // a pre-exposure change: the same words, the same picture
    {
        rt::RelitModel model;
        model.valid = true;
        model.bounce = {1.0F, 1.0F, 1.0F};
        rt::RelitVertex vertex;
        vertex.used = true;
        vertex.normal = {0.0F, 1.0F, 0.0F};
        vertex.sun = 1.0F;
        vertex.sky = 0.8F;
        vertex.bounce = {2e-8F, 2e-8F, 2e-8F};
        vertex.tint = {0.5F, 0.4F, 0.3F};
        vertex.lamp = {3e-6F, 2e-6F, 1e-6F};
        const rt::DayRgb moon{1.17e-7F, 1.0e-7F, 0.73e-7F}; // (a full moon's light per N.L, physical, in the unit)
        const rt::DayRgb sky{2e-8F, 2.2e-8F, 3e-8F};
        bool same_words = true;
        bool same_picture = true;
        std::array<float, 3> first{};
        for (const float pre : {1.0F, 4096.0F, 65536.0F}) {
            // (the published state carries its light pre-exposed; relit takes the physical light from it - rt_relit_world
            // day_scales divides the pre-exposure out)
            rt::DayRgb sun_pre{};
            rt::DayRgb sky_pre{};
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(sun_pre, ch) = core::at(moon, ch) * pre;
                core::at(sky_pre, ch) = core::at(sky, ch) * pre;
            }
            const rt::RelitLighting lighting{.toward = {0.0F, 1.0F, 0.0F},
                                             .sun = rt::scaled(sun_pre, 1.0F / pre),
                                             .sky = rt::scaled(sky_pre, 1.0F / pre),
                                             .lamps = 1.0F};
            static rt::CelWords reference{};
            const rt::CelWords words = rt::cel_stream_words(model, vertex, lighting);
            if (pre == 1.0F) {
                reference = words;
            }
            same_words = same_words && words == reference;
            // drawn: the store x the pre-exposure (the draws), shown: over it (the meter divides it out)
            const std::array<float, 3> stored = rt::stored_light(core::at(words, rt::kCelColourWord));
            std::array<float, 3> shown{};
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(shown, ch) = (core::at(stored, ch) * pre) / pre;
            }
            if (pre == 1.0F) {
                first = shown;
            }
            for (std::size_t ch = 0; ch < 3; ++ch) {
                same_picture = same_picture && std::abs(core::at(shown, ch) - core::at(first, ch)) <= 1e-6F * core::at(first, ch);
            }
        }
        tally->check(same_words && same_picture,
                     "a pre-exposure change (1 -> 4096 -> 65536) writes the same store - no relight - and shows the same "
                     "picture");
    }
    // the lamps by physics
    {
        const auto lamp_at = [](rt::EmitterKind kind, const rt::Rgbf& light) {
            rt::RelitLamp lamp;
            lamp.position = {0.0F, 300.0F, 0.0F};
            lamp.core = 10.0F;
            lamp.reach = 600.0F;
            lamp.shape = rt::EmitterShape::kPoint;
            lamp.kind = kind;
            lamp.light = light;
            lamp.switch_sky = 0.01F; // (outdoors: a photocell's switch)
            return lamp;
        };
        const rt::Rgbf sodium = rt::blackbody_colour(2050.0F); // (a high-pressure sodium lamp's colour: ~2050 K)
        const rt::Rgbf magenta{0.9F, 0.05F, 0.8F};   // (a pink sign's card)
        std::vector<rt::RelitLamp> lamps{lamp_at(rt::EmitterKind::kGlow, rt::scaled(sodium, 0.2F)),
                                         lamp_at(rt::EmitterKind::kSelfLit, {}),
                                         lamp_at(rt::EmitterKind::kGlow, {}),
                                         lamp_at(rt::EmitterKind::kGlow, rt::scaled(magenta, 0.2F))};
        // the third: told by the bake, its flux 860 000 lm (set from the photometry's inverse)
        lamps[2].solved = true;
        const float sodium_luma = (0.2126F * sodium[0]) + (0.7152F * sodium[1]) + (0.0722F * sodium[2]);
        lamps[2].light = rt::scaled(sodium, rt::relit_lamp_intensity_for(lamps[2], 860000.0, unit_lux) / sodium_luma);
        const std::vector<rt::RelitLampTold> told{rt::RelitLampTold::kNoEdges, rt::RelitLampTold::kOffInBake,
                                                  rt::RelitLampTold::kSolved, rt::RelitLampTold::kRunOff};
        const std::vector<float> areas{0.1F, 0.05F, 0.1F, 0.02F};
        const std::vector<rt::Rgbf> own{sodium, rt::blackbody_colour(2100.0F), sodium, magenta};
        (void)rt::relit_lamp_models(lamps, told, areas, own, unit_lux);
        const rt::FixtureValues& hps = rt::fixture_values(rt::LampFixture::kSodiumStreet);
        const double want0 = 3.14159265358979 * static_cast<double>(hps.luminance) * 0.1;
        const double want1 = 3.14159265358979 * static_cast<double>(hps.luminance) * 0.05;
        const rt::FixtureValues& neon = rt::fixture_values(rt::LampFixture::kNeon);
        const double want3 = 3.14159265358979 * static_cast<double>(neon.luminance) * 0.02;
        const auto close_to = [](double got, double want) { return std::abs(got - want) <= 0.01 * want; };
        tally->check(lamps[0].source == static_cast<uint8_t>(rt::RelitLampSource::kModel) &&
                         lamps[0].fixture == static_cast<uint8_t>(rt::LampFixture::kSodiumStreet) &&
                         close_to(lamps[0].lumens, want0) && lamps[0].luminance == hps.luminance,
                     text::format("a glow the bake can't tell (no edges): a sodium street light by its colour, pi L A = %.0f "
                                  "lm from 0.1 m^2 at %.0f cd/m^2 (%.0f lm)",
                                  static_cast<double>(lamps[0].lumens), static_cast<double>(hps.luminance), want0));
        tally->check(lamps[1].source == static_cast<uint8_t>(rt::RelitLampSource::kModel) && close_to(lamps[1].lumens, want1),
                     text::format("a lamp head off in the afternoon bake (a candidate, outdoors): its kind's flux %.0f lm "
                                  "(%.0f)",
                                  static_cast<double>(lamps[1].lumens), want1));
        tally->check(lamps[2].source == static_cast<uint8_t>(rt::RelitLampSource::kImplausible) &&
                         close_to(lamps[2].lumens, want0) && !lamps[2].solved,
                     text::format("an implausible solve (860 000 lm from a 0.1 m^2 lens: %.3g cd/m^2) falls back to the "
                                  "model: %.0f lm",
                                  860000.0 / (3.14159265358979 * 0.1), static_cast<double>(lamps[2].lumens)));
        const float most = std::max({lamps[3].light[0], lamps[3].light[1], lamps[3].light[2]});
        tally->check(lamps[3].fixture == static_cast<uint8_t>(rt::LampFixture::kNeon) && close_to(lamps[3].lumens, want3) &&
                         most > 0.0F && lamps[3].light[1] < 0.2F * most,
                     text::format("a magenta card (a run-off solve): a neon tube in its own colour, %.0f lm (%.0f) - not a "
                                  "street lamp's flux",
                                  static_cast<double>(lamps[3].lumens), want3));
        // the lamp head in the frame: its emission (the luminance in the unit, its colour) x the pre-exposure, read
        // over the pre-exposure in cd/m^2 - the model's luminance (luma)
        rt::RelitVertex head;
        head.used = true;
        head.normal = {0.0F, -1.0F, 0.0F};
        const float y = (0.2126F * lamps[0].light[0]) + (0.7152F * lamps[0].light[1]) + (0.0722F * lamps[0].light[2]);
        head.emit = rt::scaled(lamps[0].light, lamps[0].luminance / unit_cd / y);
        rt::RelitModel model;
        model.valid = true;
        const rt::CelWords words = rt::cel_stream_words(model, head, {.toward = {0.0F, 1.0F, 0.0F}, .lamps = 1.0F});
        const float pre = 2000.0F;
        const std::array<float, 3> emitted = rt::stored_light(core::at(words, rt::kCelEmitWord));
        const float frame_luma = ((0.2126F * emitted[0]) + (0.7152F * emitted[1]) + (0.0722F * emitted[2])) * pre;
        const float cd = frame_luma / pre * unit_cd;
        tally->check(std::abs(cd - hps.luminance) <= 0.01F * hps.luminance && frame_luma < 65504.0F,
                     text::format("a lamp head's luminance in the frame: %.0f cd/m^2 (the model's %.0f), %.1f in the "
                                  "pre-exposed frame",
                                  static_cast<double>(cd), static_cast<double>(hps.luminance),
                                  static_cast<double>(frame_luma)));
    }
    // (round U0 COLOUR - rt_relit.h kWhiteLightLeastKelvin) a white lamp's light is a black body's. Three street lights
    // the bake told, their solved colours 4 500 K pushed toward green (the solve's channel error: Duv +0.01); a fourth
    // glow of the kind the bake couldn't tell, drawn a pale cyan (7 860 K +0.010 Duv - Training's high-bay cards); a
    // point light of the level's in the same cyan; a magenta sign's card.
    {
        const auto glow_at = [](float x, const rt::Rgbf& light) {
            rt::RelitLamp lamp;
            lamp.position = {x, 300.0F, 0.0F};
            lamp.core = 10.0F;
            lamp.reach = 600.0F;
            lamp.shape = rt::EmitterShape::kPoint;
            lamp.kind = rt::EmitterKind::kGlow;
            lamp.light = light;
            lamp.switch_sky = 0.01F;
            return lamp;
        };
        rt::Rgbf greenish = rt::blackbody_colour(4500.0F);
        greenish[1] *= 1.06F;
        const rt::Rgbf cyan{0.273F, 0.349F, 0.377F};
        const rt::Rgbf magenta{0.9F, 0.05F, 0.8F};
        std::vector<rt::RelitLamp> lamps;
        const rt::FixtureValues& street = rt::fixture_values(rt::LampFixture::kWhiteStreet);
        const float greenish_y = (0.2126F * greenish[0]) + (0.7152F * greenish[1]) + (0.0722F * greenish[2]);
        for (int k = 0; k < 3; ++k) {
            rt::RelitLamp lamp = glow_at(static_cast<float>(k) * 2000.0F, greenish);
            lamp.solved = true;
            lamp.light = rt::scaled(greenish, rt::relit_lamp_intensity_for(lamp, street.lumens, unit_lux) / greenish_y);
            lamps.push_back(lamp);
        }
        lamps.push_back(glow_at(8000.0F, rt::scaled(cyan, 0.2F)));
        rt::RelitLamp point = glow_at(10000.0F, rt::scaled(cyan, 0.2F));
        point.kind = rt::EmitterKind::kPoint;
        point.game_light = 0x5150U;
        lamps.push_back(point);
        lamps.push_back(glow_at(12000.0F, rt::scaled(magenta, 0.2F)));
        const std::vector<rt::RelitLampTold> told{rt::RelitLampTold::kSolved,  rt::RelitLampTold::kSolved,
                                                  rt::RelitLampTold::kSolved,  rt::RelitLampTold::kNoEdges,
                                                  rt::RelitLampTold::kNoEdges, rt::RelitLampTold::kNoEdges};
        const std::vector<float> areas{0.1F, 0.1F, 0.1F, 0.1F, 0.0F, 0.02F};
        const std::vector<rt::Rgbf> own{greenish, greenish, greenish, cyan, cyan, magenta};
        // (round U0b LIGHT COLOUR) the bake's evidence where they shine: the first two street lights 4 200 K, the third
        // none (too little of its light in the bake), the cyan glow 6 570 K (Training's floor: the bake's own light
        // there), the point light and the sign none
        std::vector<rt::RelitLampEvidence> evidence(lamps.size());
        evidence[0] = {.hue = rt::blackbody_colour(4200.0F), .vertices = 40.0F};
        evidence[1] = {.hue = rt::scaled(rt::blackbody_colour(4200.0F), 1.3F), .vertices = 25.0F};
        evidence[2] = {.hue = rt::blackbody_colour(9000.0F), .vertices = 2.0F};
        evidence[3] = {.hue = rt::blackbody_colour(6570.0F), .vertices = 60.0F};
        const rt::LampModelCounts counts = rt::relit_lamp_models(lamps, told, areas, own, unit_lux, evidence);
        const auto hue = [](const rt::Rgbf& c) {
            const float y = (0.2126F * c[0]) + (0.7152F * c[1]) + (0.0722F * c[2]);
            return y > 0.0F ? rt::scaled(c, 1.0F / y) : rt::Rgbf{};
        };
        const auto same_hue = [&hue](const rt::Rgbf& a, const rt::Rgbf& b) {
            const rt::Rgbf ha = hue(a);
            const rt::Rgbf hb = hue(b);
            return std::abs(ha[0] - hb[0]) <= 2e-3F && std::abs(ha[1] - hb[1]) <= 2e-3F && std::abs(ha[2] - hb[2]) <= 2e-3F;
        };
        const auto told_at = [&same_hue](const rt::RelitLamp& lamp, float kelvin) {
            return luma(lamp.light) > 0.0F && same_hue(lamp.light, rt::blackbody_colour(kelvin));
        };
        const float nominal = rt::fixture_values(rt::LampFixture::kWhiteStreet).kelvin;
        tally->check(lamps[0].source == static_cast<uint8_t>(rt::RelitLampSource::kSolved) && told_at(lamps[0], 4200.0F) &&
                         told_at(lamps[1], 4200.0F) && told_at(lamps[2], std::clamp(nominal, rt::kWhiteLightLeastKelvin,
                                                                                    rt::kWhiteLightMostKelvin)),
                     text::format("(round U0b) white lamps the bake told: a black body's light at the bake's evidence where "
                                  "they shine (4 200 K - not their solve's 4 500 K + 0.01 Duv), r / g / b per luminance "
                                  "%.3f / %.3f / %.3f; one with too little evidence at its fixture's nominal %.0f K",
                                  static_cast<double>(hue(lamps[0].light)[0]), static_cast<double>(hue(lamps[0].light)[1]),
                                  static_cast<double>(hue(lamps[0].light)[2]), static_cast<double>(nominal)));
        tally->check(lamps[3].source == static_cast<uint8_t>(rt::RelitLampSource::kModel) &&
                         lamps[3].fixture == static_cast<uint8_t>(rt::LampFixture::kWhiteStreet) && told_at(lamps[3], 6570.0F),
                     text::format("(round U0b) a white glow the bake couldn't tell, drawn pale cyan: the bake's light where "
                                  "it shines (6 570 K) by the same rule, not its card's %.0f K nor a level median - r / g / "
                                  "b per luminance %.3f / %.3f / %.3f",
                                  static_cast<double>(rt::colour_kelvin(cyan)), static_cast<double>(hue(lamps[3].light)[0]),
                                  static_cast<double>(hue(lamps[3].light)[1]), static_cast<double>(hue(lamps[3].light)[2])));
        tally->check(told_at(lamps[4], rt::kWhiteLightMostKelvin) && luma(lamps[5].light) > 0.0F &&
                         same_hue(lamps[5].light, magenta) && counts.white_by_evidence == 3 && counts.white_by_authored == 1 &&
                         counts.white_by_fixture == 1 && counts.coloured == 1,
                     text::format("(round U0b) the level's own white point light with no evidence: a black body at its "
                                  "authored colour's temperature (%.0f K, held to a white light's %.0f K); a magenta sign "
                                  "keeps its authored colour - colours by evidence %zu, authored %zu, fixture %zu, coloured "
                                  "%zu",
                                  static_cast<double>(rt::colour_kelvin(cyan)),
                                  static_cast<double>(rt::kWhiteLightMostKelvin), counts.white_by_evidence,
                                  counts.white_by_authored, counts.white_by_fixture, counts.coloured));
    }
}

// (the lamp solve check) The fixture table against its sources (lamp_fixtures.h: [F] Flagstaff's lamp tables, [P] the
// Philips / Signify leaflets, [D] DIALux's luminance table, [W] Wikipedia's, [C] CIE 150's sign limits) - each figure
// within its cited range; and the art's exposure: lamps solved at an art exposure of 400 x (the bake's pools) come back
// in lumens within 10 % of their true flux, a row of fittings is a lamp, an implausible flux after the exposure takes
// the model.
void check_lamp_solve(Tally* tally)
{
    constexpr double kPiD = 3.14159265358979;
    const auto in = [](double value, double least, double most) { return value >= least && value <= most; };
    const rt::FixtureValues& hps = rt::fixture_values(rt::LampFixture::kSodiumStreet);
    const rt::FixtureValues& white = rt::fixture_values(rt::LampFixture::kWhiteStreet);
    const rt::FixtureValues& tube = rt::fixture_values(rt::LampFixture::kTube);
    const rt::FixtureValues& panel = rt::fixture_values(rt::LampFixture::kPanel);
    const rt::FixtureValues& bulb = rt::fixture_values(rt::LampFixture::kBulb);
    const rt::FixtureValues& neon = rt::fixture_values(rt::LampFixture::kNeon);
    const rt::FixtureValues& sign = rt::fixture_values(rt::LampFixture::kSign);
    bool ordered = true;
    for (std::size_t kind = 1; kind < rt::kLampFixtures; ++kind) {
        const rt::FixtureValues& v = rt::fixture_values(static_cast<rt::LampFixture>(kind));
        ordered = ordered && v.least <= v.luminance && v.luminance <= v.most && v.least_lumens <= v.lumens &&
                  v.lumens <= v.most_lumens && v.least_area < v.most_area;
    }
    tally->check(ordered, "each fixture's typical luminance and flux lie within its own range");
    tally->check(in(hps.lumens, 2250, 55800) && hps.least_lumens >= 2250 && hps.most_lumens <= 55800 &&
                     in(hps.kelvin, 1900, 2000),
                 "sodium street light: flux within HPS 35 W 2 250 [F] - 400 W PIA Plus 55 800 lm [P], 1900 - 2000 K [P]");
    tally->check(in(white.lumens, 3400, 50000) && white.least_lumens >= 3400 && white.most_lumens <= 50000,
                 "white street light: flux within 3 400 (50 W metal halide, 63 W LED) - 50 000 lm (450 W metal halide) [F]");
    // (a T8 32 W: 3 100 lm [F] over pi x 26 mm x 1.2 m)
    const double t8 = 3100.0 / (kPiD * kPiD * 0.026 * 1.2);
    tally->check(in(tube.lumens, 1190, 9500) && tube.least_lumens >= 1190 && tube.most_lumens <= 9500 &&
                     in(tube.luminance, 4000, 17000) && in(12000, tube.least, tube.most) && tube.least >= 4000 &&
                     std::abs(tube.luminance - t8) <= 0.02 * t8,
                 text::format("fluorescent tube: flux within T12 21 W 1 190 - T12 HO 9 500 lm [F]; %.0f cd/m^2 (a T8's "
                              "3 100 lm over its surface %.0f) within 4 000 - 17 000 [D], [W]'s 12 000 within its range",
                              static_cast<double>(tube.luminance), t8));
    const double led_panel = 3600.0 / (kPiD * 0.36);
    tally->check(in(panel.lumens, 3400, 3600) && std::abs(panel.luminance - led_panel) <= 0.02 * led_panel,
                 text::format("ceiling panel: a 600 x 600 panel's 3 400 - 3 600 lm [P], %.0f cd/m^2 over 0.36 m^2 (%.0f)",
                              static_cast<double>(panel.luminance), led_panel));
    const double frosted = 855.0 / (kPiD * 4.0 * kPiD * 0.03 * 0.03);
    tally->check(in(bulb.lumens, 120, 3850) && bulb.least_lumens >= 120 && in(bulb.luminance, 20000, 50000) &&
                     bulb.most >= 130000 && std::abs(bulb.luminance - frosted) <= 0.02 * frosted,
                 text::format("bulb: a 60 W's 855 lm [F]; %.0f cd/m^2 (over a 60 mm frosted sphere %.0f) within 20 000 - "
                              "50 000 [D]; [W]'s frosted 130 000 within its range",
                              static_cast<double>(bulb.luminance), frosted));
    // (red neon, 15 mm at 30 mA: 39 lm/ft [F] over pi d per metre)
    const double red = (39.0 / 0.3048) / (kPiD * kPiD * 0.015);
    const double deep_blue = (2.0 / 0.3048) / (kPiD * kPiD * 0.015);
    tally->check(std::abs(neon.luminance - red) <= 0.02 * red && neon.least <= deep_blue * 1.1 &&
                     neon.least >= deep_blue * 0.9,
                 text::format("neon tube: %.0f cd/m^2 (red 15 mm, 39 lm/ft [F]: %.0f), least %.0f (deep blue 2 lm/ft: %.0f)",
                              static_cast<double>(neon.luminance), red, static_cast<double>(neon.least), deep_blue));
    tally->check(in(sign.luminance, 50, 1000) && sign.least >= 50 && sign.most <= 1000,
                 "sign or lit window: within CIE 150's sign limits, E1 50 - E4 1 000 cd/m^2 [C]");

    // the art's exposure: five sodium glows outdoors told by the bake at 400 x their true flux; their kind's typical
    // flux the median of the true ones
    const double unit_lux = rt::unit_illuminance();
    constexpr double kArt = 400.0;
    const std::array<double, 6> truth{6300.0, 9500.0, 16000.0, 9500.0, 4000.0, 900000.0};
    const rt::Rgbf sodium = rt::blackbody_colour(2000.0F);
    std::vector<rt::RelitLamp> lamps;
    std::vector<rt::RelitLampTold> told;
    std::vector<float> areas;
    std::vector<rt::Rgbf> own;
    for (const double lumens : truth) {
        rt::RelitLamp lamp;
        lamp.position = {0.0F, 300.0F, 0.0F};
        lamp.core = 10.0F;
        lamp.reach = 600.0F;
        lamp.kind = rt::EmitterKind::kGlow;
        lamp.switch_sky = 0.01F;
        lamp.solved = true;
        const float y = (0.2126F * sodium[0]) + (0.7152F * sodium[1]) + (0.0722F * sodium[2]);
        lamp.light = rt::scaled(sodium, rt::relit_lamp_intensity_for(lamp, lumens * kArt, unit_lux) / y);
        lamps.push_back(lamp);
        told.push_back(rt::RelitLampTold::kSolved);
        areas.push_back(0.1F);
        own.push_back(sodium);
    }
    // the sixth's true flux, 900 000 lm, is no street light's: after the exposure it takes the model
    const rt::LampModelCounts counts = rt::relit_lamp_models(lamps, told, areas, own, unit_lux);
    bool recovered = true;
    double worst = 0.0;
    for (std::size_t li = 0; li + 1 < truth.size(); ++li) {
        const double error = std::abs(static_cast<double>(lamps[li].lumens) - truth[li]) / truth[li];
        worst = std::max(worst, error);
        recovered = recovered && error <= 0.10 && lamps[li].source == static_cast<uint8_t>(rt::RelitLampSource::kSolved);
    }
    tally->check(recovered && std::abs(counts.exposure * kArt - 1.0) <= 0.10 && counts.exposure_lamps == truth.size(),
                 text::format("solved lamps at the art's 400 x come back in lumens within %.1f %% of their true flux (10 %% "
                              "allowed): the exposure %.3g x 400 = %.3f, from %zu lamps",
                              100.0 * worst, counts.exposure, counts.exposure * kArt, counts.exposure_lamps));
    tally->check(lamps[5].source == static_cast<uint8_t>(rt::RelitLampSource::kImplausible) &&
                     std::abs(static_cast<double>(lamps[5].lumens) - (kPiD * static_cast<double>(hps.luminance) * 0.1)) <=
                         0.01 * kPiD * static_cast<double>(hps.luminance) * 0.1,
                 text::format("a lamp measured at 900 000 lm in physical units (after the exposure) is no street light's: "
                              "the model's %.0f lm",
                              static_cast<double>(lamps[5].lumens)));
    // fewer than kLeastExposureLamps told: no exposure, the model
    {
        std::vector<rt::RelitLamp> two(lamps.begin(), lamps.begin() + 2);
        const std::vector<rt::RelitLampTold> two_told(2, rt::RelitLampTold::kSolved);
        const rt::LampModelCounts few = rt::relit_lamp_models(two, two_told, std::span(areas).first(2),
                                                              std::span(own).first(2), unit_lux);
        tally->check(!(few.exposure > 0.0) && two[0].source == static_cast<uint8_t>(rt::RelitLampSource::kImplausible),
                     "two solved lamps tell no exposure: the model");
    }
    // a row of fittings: a line 9.75 m long, 0.1 m of luminous width - sized, 4 fittings; a 9.75 m strip 8 mm wide is no
    // tube's
    {
        rt::RelitLamp row;
        row.shape = rt::EmitterShape::kLine;
        row.half_length = static_cast<float>(4.875 * 39.37);
        const rt::LampFixtures fittings = rt::lamp_fixtures(row, rt::LampFixture::kTube, 0.975F);
        const rt::LampFixtures strip = rt::lamp_fixtures(row, rt::LampFixture::kTube, 0.078F);
        tally->check(fittings.sized && fittings.count == 4.0 && !strip.sized,
                     text::format("a row of tubes 9.75 m x 0.1 m: %s, %.0f fittings; a strip 8 mm wide: %s",
                                  fittings.sized ? "sized" : "not sized", fittings.count, strip.sized ? "sized" : "not sized"));
    }
}

// (round indoor lamps) A hall lit evenly by a lamp whose pool shows no edge (a broad panel: the bake's light level
// tells it, not its shape), a pool with no lamp listed (found above it at its mount), the high-bay fixture by mounting
// height, a lamp's mount over its floors.
void check_indoor_lamps(Tally* tally)
{
    constexpr float kSide = 600.0F;
    constexpr float kHeight = 400.0F;
    constexpr float kBounce = 0.05F;
    constexpr Rgbf kTint{0.6F, 0.6F, 0.6F};
    constexpr Rgbf kTrue{0.8F, 0.8F, 0.7F};
    rt::RelitMesh hall;
    const std::array<Face, 6> faces{{
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {kSide, 0.0F, kSide}, .across = {0.0F, 0.0F, -kSide}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {kSide, 0.0F, 0.0F}, .across = {-kSide, 0.0F, 0.0F}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {0.0F, 0.0F, kSide}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, kHeight, 0.0F}},
        {.corner = {0.0F, kHeight, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {kSide, 0.0F, 0.0F}},
        {.corner = {0.0F, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}},
    }};
    constexpr uint32_t kSteps = 16;
    for (const Face& face : faces) {
        add_face(&hall, face, kSteps);
    }
    for (auto& triangle : hall.triangles) {
        std::swap(std::get<1>(triangle), std::get<2>(triangle));
    }
    hall.id = kCpuIds + 7;
    // a yard far off that no lamp reaches: the level's tint there (the bounce alone)
    rt::RelitMesh yard;
    add_face(&yard, {.corner = {5000.0F, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}}, kSteps);
    for (auto& triangle : yard.triangles) {
        std::swap(std::get<1>(triangle), std::get<2>(triangle));
    }
    yard.id = kCpuIds + 8;
    std::vector<rt::RelitMesh> meshes{hall, yard};
    CpuTracer cpu(meshes);
    std::vector<rt::RelitVertices> light(meshes.size());
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        rt::relit_normals(core::at(meshes, mi), 1.0F, &core::at(light, mi));
        for (rt::RelitVertex& vertex : core::at(light, mi)) {
            vertex.bounce = {kBounce, kBounce, kBounce};
        }
    }
    // the hall's lamp: a broad glow panel under the ceiling - its light nearly even over the floor
    std::vector<rt::RelitLamp> lamps{{.position = {kSide * 0.5F, kHeight - 2.0F, kSide * 0.5F}, .size = 2.0F,
                                      .light = {0.9F, 0.9F, 0.8F}, .core = 4000.0F, .reach = 1500.0F,
                                      .shape = rt::EmitterShape::kPanel, .axis = {0.0F, -1.0F, 0.0F},
                                      .kind = rt::EmitterKind::kGlow}};
    rt::RelitStats stats;
    rt::RelitLampLinks links;
    rt::trace_relit_lamps(meshes, {}, lamps, cpu, &light, &stats, &links);
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        rt::RelitMesh& mesh = core::at(meshes, mi);
        mesh.colours.assign(mesh.positions.size(), 0U);
        const rt::RelitMeshLinks& here = core::at(links, mi);
        for (std::size_t vi = 0; vi < mesh.positions.size(); ++vi) {
            Rgbf lamp{};
            if (vi + 1 < here.first.size()) {
                for (uint32_t k = core::at(here.first, vi); k < core::at(here.first, vi + 1); ++k) {
                    lamp = rt::plus(lamp, rt::scaled(kTrue, core::at(here.links, k).weight));
                }
            }
            // (each vertex's paint its own, 0.6 x 0.2 - 1.8: the edges see the paint, not the lamp's gentle slope)
            const double strayed = std::sin((static_cast<double>(vi) * 12.9898) + (static_cast<double>(mi) * 78.233)) * 43758.5453;
            const float paint = 0.2F + (1.6F * static_cast<float>(strayed - std::floor(strayed)));
            core::at(mesh.colours, vi) =
                to_argb(times_rgb(rt::scaled(kTint, paint), rt::plus(lamp, {kBounce, kBounce, kBounce})));
        }
    }
    rt::RelitModel model;
    model.valid = true;
    model.sunless = true;
    model.bounce = {1.0F, 1.0F, 1.0F};
    model.error = 0.05F;
    rt::solve_relit_lamps(meshes, light, links, lamps, &model);
    // (the edges tell it - its size short: the instrument's shrink under paint that strays as much as the lamp's slope
    // - an open item; the level's own tint, what the level's measure reads a room's surplus against, is the paint's)
    const bool close = lamps.front().solved && std::abs(model.level_tint - std::get<1>(kTint)) <= 0.05F;
    tally->check(close, text::format("a hall lit evenly by its lamp: the lamp told - %.3f %.3f %.3f (true "
                                     "%.2f %.2f %.2f); the level's tint %.3f (true %.2f), %zu told by the light's level",
                                     static_cast<double>(std::get<0>(lamps.front().light)),
                                     static_cast<double>(std::get<1>(lamps.front().light)),
                                     static_cast<double>(std::get<2>(lamps.front().light)),
                                     static_cast<double>(std::get<0>(kTrue)), static_cast<double>(std::get<1>(kTrue)),
                                     static_cast<double>(std::get<2>(kTrue)), static_cast<double>(model.level_tint),
                                     static_cast<double>(std::get<1>(kTint)), model.lamps_by_level));
    rt::relit_lamp_mounts(meshes, light, links, lamps);
    tally->check(std::abs(lamps.front().mount - (kHeight - 2.0F)) <= 1.0F,
                 text::format("a lamp's mount over its floors %.1f (true %.1f)", static_cast<double>(lamps.front().mount),
                              static_cast<double>(kHeight - 2.0F)));
    const auto kind_at = [](float metres) {
        return rt::fixture_of({.shape = 1, .axis = {0.0F, -1.0F, 0.0F}, .colour = {1.0F, 1.0F, 1.0F}, .indoors = true,
                               .mount = metres});
    };
    tally->check(kind_at(10.0F) == rt::LampFixture::kHighBay && kind_at(3.0F) == rt::LampFixture::kPanel,
                 "a roofed fitting 10 m over its floor is a high-bay, 3 m over it a ceiling panel (25 ft: Title 24)");
    const rt::FixtureValues& bay = rt::fixture_values(rt::LampFixture::kHighBay);
    tally->check(bay.lumens >= bay.least_lumens && bay.lumens <= bay.most_lumens && bay.most_lumens >= 36000.0F &&
                     bay.least_lumens <= 17250.0F,
                 "the high-bay's flux range holds a 400 W metal halide's 36 000 lm and a 150 W LED's 17 250 lm");
}

// (round LAMPS2 - lights come from the fixtures) Which lamps light, and from what: a lamp outside the playable bounds is a
// backdrop (no lamp); a pool card marks the fixture in its cone over it and leaves (a pool under the open sky leaves with
// no fixture marked); a halo card marks the fixture it was drawn round and leaves, one with no fixture at it stays (its
// head is looked for on a fitting drawn lit); a light node takes the nearest glowing fixture within its reach, one with
// none stays where it was authored. No lamp is moved.
void check_fixture_owners(Tally* tally)
{
    constexpr float kSide = 600.0F;
    constexpr float kHeight = 400.0F;
    rt::RelitMesh hall;
    // (the floor and a ceiling over it)
    add_face(&hall, {.corner = {0.0F, 0.0F, 0.0F}, .across = {kSide, 0.0F, 0.0F}, .up = {0.0F, 0.0F, kSide}}, 8);
    add_face(&hall, {.corner = {0.0F, kHeight, 0.0F}, .across = {0.0F, 0.0F, kSide}, .up = {kSide, 0.0F, 0.0F}}, 8);
    hall.id = kCpuIds + 9;
    const std::vector<rt::RelitMesh> meshes{hall};
    CpuTracer cpu(meshes);
    constexpr float kCardCore = 290.0F;
    const rt::RelitLamp pool{.position = {kSide * 0.5F, kCardCore, kSide * 0.5F}, .size = 400.0F,
                             .light = {1.0F, 1.0F, 1.0F}, .core = kCardCore, .reach = 1500.0F,
                             .shape = rt::EmitterShape::kPanel, .axis = {0.0F, 1.0F, 0.0F}, .kind = rt::EmitterKind::kGlow};
    // (a troffer's tube texels under the ceiling, 30 units to one side of the pool's centre)
    const rt::RelitLamp troffer{.position = {(kSide * 0.5F) + 30.0F, kHeight - 10.0F, kSide * 0.5F}, .size = 10.0F,
                                .light = {0.9F, 0.9F, 0.9F}, .core = 20.0F, .reach = 600.0F,
                                .shape = rt::EmitterShape::kLine, .axis = {1.0F, 0.0F, 0.0F}, .half_length = 60.0F,
                                .kind = rt::EmitterKind::kTextured};
    rt::RelitLamp open = pool;
    open.position = {5000.0F, kCardCore, 0.0F}; // (no ceiling, no fixture within its cone)
    // (a pillar lamp's lens - a self-lit bulb - and the square halo card drawn round it)
    const rt::RelitLamp lens{.position = {100.0F, 200.0F, 100.0F}, .size = 25.0F, .light = {1.0F, 0.8F, 0.6F},
                             .core = 25.0F, .reach = 500.0F, .kind = rt::EmitterKind::kSelfLit};
    const rt::RelitLamp halo{.position = {110.0F, 205.0F, 100.0F}, .size = 140.0F, .light = {1.0F, 0.7F, 0.4F},
                             .core = 120.0F, .reach = 900.0F, .kind = rt::EmitterKind::kGlow};
    rt::RelitLamp lone = halo; // (a card with no fixture at it)
    lone.position = {450.0F, 200.0F, 450.0F};
    rt::RelitLamp backdrop = troffer; // (a red light 12 km out: a backdrop)
    backdrop.position = {12000.0F, 900.0F, 1800.0F};
    constexpr uint32_t kNear = 0x1234U;
    constexpr uint32_t kBare = 0x5678U;
    const rt::RelitLamp node{.position = {100.0F, 150.0F, 100.0F}, .light = {1.0F, 1.0F, 1.0F}, .reach = 300.0F,
                             .kind = rt::EmitterKind::kPoint, .game_light = kNear, .game_on = 1.0F};
    rt::RelitLamp bare = node; // (no fixture within its reach)
    bare.position = {20.0F, 20.0F, 580.0F};
    bare.game_light = kBare;
    std::vector<rt::RelitLamp> lamps{pool, troffer, open, lens, halo, lone, backdrop, node, bare};
    const rt::PlayBounds bounds{.known = true, .low = {-10.0F, -10.0F, -10.0F}, .high = {kSide + 10.0F, kHeight + 10.0F, kSide + 10.0F}};
    rt::PlayBounds wide = bounds; // (the open pool's street inside the bounds)
    wide.high = {6000.0F, kHeight + 10.0F, kSide + 10.0F};
    const rt::FixtureOwners owners = rt::relit_fixture_owners(&lamps, wide, meshes, {}, cpu);
    // left: the troffer (0), the lens carrying the node (1), the lone card (2), the bare node (3)
    const std::vector<uint32_t> moved{rt::kNoEmitter, 0U, rt::kNoEmitter, 1U, rt::kNoEmitter, 2U, rt::kNoEmitter,
                                      rt::kNoEmitter, 3U};
    tally->check(owners.moved_to == moved && lamps.size() == 4,
                 text::format("fixtures: %zu lamps left (4 wanted), each lamp's place after - the found triangles' lamps "
                              "renumbered with the list (%zu backdrops, %zu of %zu pools and %zu of %zu cards on a fixture, "
                              "%zu of %zu nodes)",
                              lamps.size(), owners.backdrops, owners.pools_on_fixtures, owners.pool_cards,
                              owners.cards_on_fixtures, owners.cards, owners.nodes_on_fixtures, owners.nodes));
    if (lamps.size() != 4) {
        return;
    }
    const rt::RelitLamp& lit_troffer = lamps.at(0);
    const rt::RelitLamp& lit_lens = lamps.at(1);
    tally->check(lit_troffer.marked && lit_troffer.position == troffer.position && lit_troffer.kind == rt::EmitterKind::kTextured &&
                     !rt::unconfirmed_candidate(lit_troffer),
                 "a pool card marks the troffer over it (the troffer lights, unmoved; the card is its look)");
    tally->check(lit_lens.marked && lit_lens.game_light == kNear && lit_lens.position == lens.position &&
                     lit_lens.node_at == node.position,
                 "a halo card marks the lens it was drawn round; the light node takes that lens (its place kept for it)");
    tally->check(lamps.at(2).kind == rt::EmitterKind::kGlow && lamps.at(3).kind == rt::EmitterKind::kPoint &&
                     lamps.at(3).position == bare.position && lamps.at(3).game_light == kBare,
                 "a card with no fixture stays (a fitting drawn lit is its head, or nothing); a node with no fixture in "
                 "its reach stays at its authored place");
    tally->check(owners.backdrops == 1 && owners.pool_cards == 2 && owners.pools_on_fixtures == 1 && owners.cards == 2 &&
                     owners.cards_on_fixtures == 1 && owners.nodes_on_fixtures == 1,
                 text::format("the counts: %zu backdrop, %zu of %zu pools and %zu of %zu cards on fixtures",
                              owners.backdrops, owners.pools_on_fixtures, owners.pool_cards, owners.cards_on_fixtures,
                              owners.cards));
    // the tight bounds: the open pool's street is outside them too
    std::vector<rt::RelitLamp> again{pool, troffer, open, backdrop};
    const rt::FixtureOwners tight = rt::relit_fixture_owners(&again, bounds, meshes, {}, cpu);
    tally->check(tight.backdrops == 2 && again.size() == 1 && again.at(0).marked,
                 text::format("backdrops by the playable bounds: %zu outside (2 wanted), %zu lamps left", tight.backdrops,
                              again.size()));
    // (rule 2) two signs drawn in textures on a wall, both marked by a card: the one the original drew unshaded (its own
    // light) emits, the one the bake shaded like the wall (a printed poster) doesn't
    const rt::RelitLamp sign{.position = {0.0F, 150.0F, 0.0F}, .size = 40.0F, .light = {0.9F, 0.9F, 0.9F}, .core = 30.0F,
                             .reach = 400.0F, .shape = rt::EmitterShape::kPanel, .axis = {1.0F, 0.0F, 0.0F},
                             .kind = rt::EmitterKind::kTextured, .marked = true, .unshaded = true};
    rt::RelitLamp poster = sign;
    poster.unshaded = false;
    std::vector<rt::RelitLamp> walls{sign, poster};
    const std::vector<rt::RelitLampTold> walls_told{rt::RelitLampTold::kNoEdges, rt::RelitLampTold::kNoEdges};
    const std::vector<float> walls_area{0.5F, 0.5F};
    const std::vector<rt::Rgbf> walls_own{sign.light, poster.light};
    (void)rt::relit_lamp_models(walls, walls_told, walls_area, walls_own, rt::unit_illuminance());
    tally->check(walls.at(0).fixture == static_cast<uint8_t>(rt::LampFixture::kSign) && walls.at(0).lumens > 0.0F &&
                     !(walls.at(1).lumens > 0.0F) &&
                     walls.at(1).source == static_cast<uint8_t>(rt::RelitLampSource::kNotAFixture),
                 text::format("a lit sign (drawn unshaded) emits %.0f lm; a poster the bake shaded %.0f lm (none)",
                              static_cast<double>(walls.at(0).lumens), static_cast<double>(walls.at(1).lumens)));
}

// (round HAZE) A glow lamp's head on its lit fitting: a triangle larger than the fitting's whole luminous area (the flux
// at a lit fitting's dimmest face) is no part of it - Training's hanging glass boxes' 9 m^2 undersides were their lamps'
// heads; here a floor's 174 m^2 triangles under the cards' column and a 40-unit diffuser over it.
void check_fitting_heads(Tally* tally)
{
    rt::RelitLamp lamp;
    lamp.position = {0.0F, 293.0F, 0.0F};
    lamp.size = 577.0F;
    lamp.kind = rt::EmitterKind::kGlow;
    lamp.shape = rt::EmitterShape::kPanel;
    lamp.axis = {0.0F, 1.0F, 0.0F};
    lamp.lumens = 3600.0F;
    constexpr uint32_t kFullBright = 0xFF808080U;
    // the floor: a 523 x 1030 unit quad (two 174 m^2 triangles); the fitting: a 40 x 40 unit diffuser 500 units up
    // (two 0.5 m^2 triangles) - both full-bright, both under the cards' column, both facing up
    rt::RelitMesh floor;
    floor.id = 1;
    floor.positions = {{-261.5F, 0.0F, -515.0F}, {261.5F, 0.0F, -515.0F}, {261.5F, 0.0F, 515.0F}, {-261.5F, 0.0F, 515.0F}};
    floor.colours.assign(floor.positions.size(), kFullBright);
    floor.triangles = {{0U, 2U, 1U}, {0U, 3U, 2U}};
    rt::RelitMesh fitting = floor;
    fitting.id = 2;
    fitting.positions = {{-20.0F, 500.0F, -20.0F}, {20.0F, 500.0F, -20.0F}, {20.0F, 500.0F, 20.0F}, {-20.0F, 500.0F, 20.0F}};
    const std::vector<rt::RelitMesh> meshes{floor, fitting};
    const std::array<float, 4> extent{-262.0F, -516.0F, 262.0F, 516.0F};
    const std::vector<rt::FittingTriangle> found = rt::lit_fitting_triangles(meshes, {}, lamp, extent);
    std::size_t on_floor = 0;
    std::size_t on_fitting = 0;
    for (const rt::FittingTriangle& each : found) {
        (each.mesh == 0 ? on_floor : on_fitting) += 1;
    }
    const double most = rt::lit_fitting_area(lamp.lumens) / (39.37 * 39.37);
    tally->check(on_floor == 0 && on_fitting == 2,
                 text::format("a hanging lamp's head: %zu of the fitting's 2 triangles, %zu of the floor's 2 under its "
                              "cards (a fitting's luminous area at most %.2f m^2 for 3600 lm; the floor's triangles 174 m^2)",
                              on_fitting, on_floor, most));
    // a light card's mesh is never a fitting
    const std::vector<uint8_t> skipped{0, 1};
    const std::vector<rt::FittingTriangle> without = rt::lit_fitting_triangles(meshes, skipped, lamp, extent);
    tally->check(without.empty(), text::format("the fitting a light card's mesh: %zu triangles taken", without.size()));
}

// (round LAMPS3 - every light the original has, from a fixture) Drawn-lit is evidence, not a gate: a head is the fitting
// drawn lit (with none drawn lit, none - the brightest geometry was a window frame or the water); a pool card finds a
// troffer row whose middle is out of
// its cone by the row's nearest point; two pools under one fixture add their light, a halo is the same light (the
// largest); a candidate drawn lit is a lamp; a lantern pane with a pool under it is no sign; an indoor luminaire of a
// fitting's size lights though the bake calls it dark.
void check_lamps3(Tally* tally)
{
    // (1) the head: full-bright triangles only where any are drawn lit; else the brightest first
    {
        const auto triangle = [](uint32_t bright, double distance) {
            return rt::FittingTriangle{.distance = distance, .area = 10.0, .bright = bright};
        };
        const std::vector<rt::FittingTriangle> lit_one{triangle(0x80, 50.0), triangle(0x70, 1.0), triangle(0x90, 10.0)};
        const std::vector<rt::FittingTriangle> head = rt::relit_fitting_head(lit_one, 100.0);
        const std::vector<rt::FittingTriangle> dim{triangle(0x30, 1.0), triangle(0x60, 50.0), triangle(0x60, 20.0)};
        const std::vector<rt::FittingTriangle> brightest = rt::relit_fitting_head(dim, 15.0);
        tally->check(head.size() == 2 && head.at(0).bright == 0x90 && head.at(1).bright == 0x80 && brightest.empty(),
                     text::format("a head: %zu drawn-lit triangles of 3 (2 wanted, the nearest first, the dimmer left "
                                  "out); with none drawn lit %zu taken (none)",
                                  head.size(), brightest.size()));
    }
    // (2) a pool card at the end of a troffer row: the row's middle 60 degrees off the vertical, its near end over it
    constexpr float kHeight = 400.0F;
    rt::RelitMesh hall;
    add_face(&hall, {.corner = {-200.0F, 0.0F, -200.0F}, .across = {1400.0F, 0.0F, 0.0F}, .up = {0.0F, 0.0F, 400.0F}}, 4);
    hall.id = kCpuIds + 11;
    const std::vector<rt::RelitMesh> meshes{hall};
    CpuTracer cpu(meshes);
    const rt::RelitLamp row{.position = {600.0F, kHeight - 10.0F, 0.0F}, .size = 10.0F, .light = {0.9F, 0.9F, 0.9F},
                            .core = 10.0F, .reach = 800.0F, .shape = rt::EmitterShape::kLine, .axis = {1.0F, 0.0F, 0.0F},
                            .half_length = 600.0F, .kind = rt::EmitterKind::kTextured};
    rt::RelitLamp pool{.position = {0.0F, 100.0F, 0.0F}, .size = 300.0F, .light = {1.0F, 1.0F, 1.0F}, .core = 100.0F,
                       .reach = 1000.0F, .shape = rt::EmitterShape::kPanel, .axis = {0.0F, 1.0F, 0.0F},
                       .kind = rt::EmitterKind::kGlow};
    pool.card_area = 2.0F;
    rt::RelitLamp second = pool; // (a second pool under the same row)
    second.position = {300.0F, 100.0F, 0.0F};
    second.card_area = 3.0F;
    rt::RelitLamp halo = pool; // (a halo card round the row's far end)
    halo.position = {1150.0F, kHeight - 10.0F, 0.0F};
    halo.shape = rt::EmitterShape::kPoint;
    halo.core = 40.0F;
    halo.card_area = 0.5F;
    std::vector<rt::RelitLamp> lamps{row, pool, second, halo};
    const rt::PlayBounds bounds{.known = true, .low = {-300.0F, -10.0F, -300.0F}, .high = {1400.0F, kHeight + 10.0F, 300.0F}};
    const rt::FixtureOwners owners = rt::relit_fixture_owners(&lamps, bounds, meshes, {}, cpu);
    const bool one = lamps.size() == 1;
    tally->check(one && lamps.at(0).marked && lamps.at(0).pools.size() == 2 && lamps.at(0).glare == 0.5F &&
                     owners.pools_on_fixtures == 2 && owners.cards_on_fixtures == 1,
                 text::format("a troffer row's evidence: %zu lamps left (1 wanted), %zu pools on it (2 - one whose cone "
                              "holds only the row's near end), its glare %.2f m^2 (0.5)",
                              lamps.size(), one ? lamps.at(0).pools.size() : 0, one ? static_cast<double>(lamps.at(0).glare) : 0.0));
    if (one) {
        // (3) the evidence summed: two pools add, the halo is the same light
        rt::RelitLamp alone = lamps.at(0);
        alone.pools.clear();
        alone.glare = 0.0F;
        alone.switch_sky = rt::kLampAlwaysOn;
        std::vector<rt::RelitLamp> both{lamps.at(0), alone};
        both.at(0).switch_sky = rt::kLampAlwaysOn;
        const std::vector<rt::RelitLampTold> told{rt::RelitLampTold::kNoEdges, rt::RelitLampTold::kNoEdges};
        const std::vector<float> areas{0.05F, 0.05F};
        const std::vector<rt::Rgbf> own{row.light, row.light};
        (void)rt::relit_lamp_models(both, told, areas, own, rt::unit_illuminance());
        const rt::FixtureValues& values = rt::fixture_values(static_cast<rt::LampFixture>(both.at(0).fixture));
        tally->check(both.at(0).lumens >= 2.0F * values.least_lumens && both.at(0).pool_lumens > 0.0F &&
                         both.at(0).lumens >= both.at(0).pool_lumens && both.at(0).lumens > both.at(1).lumens,
                     text::format("two pools under one row bring their light: %.0f lm (their sum %.0f lm), the row alone "
                                  "%.0f lm",
                                  static_cast<double>(both.at(0).lumens), static_cast<double>(both.at(0).pool_lumens),
                                  static_cast<double>(both.at(1).lumens)));
    }
    // (4) drawn lit: a candidate is a lamp by it
    rt::RelitLamp drawn = row;
    tally->check(rt::unconfirmed_candidate(drawn) && (drawn.drawn_lit = true, !rt::unconfirmed_candidate(drawn)),
                 "a candidate drawn lit (unshaded, no sun of the bake on it) needs no other confirmation");
    // (5) a lantern's pane: a vertical panel with a pool under it is no sign
    const rt::FixtureEvidence pane{.shape = 1, .axis = {1.0F, 0.0F, 0.0F}, .colour = {1.0F, 0.95F, 0.85F}};
    rt::FixtureEvidence pooled = pane;
    pooled.pool = true;
    tally->check(rt::fixture_of(pane) == rt::LampFixture::kSign && rt::fixture_of(pooled) != rt::LampFixture::kSign,
                 "a vertical lamp-texel panel is a sign, with a pool drawn under it a luminaire's pane");
    // (6) (round LAMPS4 - was LAMPS3's indoor luminaire) a candidate of a fitting's size the bake calls dark, with no other
    // evidence: dark indoors as outdoors (bright texels with no light of their own are paint)
    rt::RelitLamp indoor = row;
    indoor.half_length = 60.0F;
    indoor.switch_sky = rt::kLampAlwaysOn;
    rt::RelitLamp outdoor = indoor;
    outdoor.switch_sky = 0.01F;
    std::vector<rt::RelitLamp> rooms{indoor, outdoor};
    const std::vector<rt::RelitLampTold> dark{rt::RelitLampTold::kDark, rt::RelitLampTold::kDark};
    const std::vector<float> tube_areas{0.3F, 0.3F};
    const std::vector<rt::Rgbf> tube_own{row.light, row.light};
    (void)rt::relit_lamp_models(rooms, dark, tube_areas, tube_own, rt::unit_illuminance());
    tally->check(!(rooms.at(0).lumens > 0.0F) && !(rooms.at(1).lumens > 0.0F),
                 text::format("a candidate the bake calls dark, no other evidence: indoors %.0f lm, outdoors %.0f lm (none)",
                              static_cast<double>(rooms.at(0).lumens), static_cast<double>(rooms.at(1).lumens)));
}

// (round LAMPS4 - evidence from the light itself) A light node takes a fitting the bake drew lit only when it was on in
// the bake: a night's light in a daylight bake stays at its authored place.
void check_lamps4(Tally* tally)
{
    constexpr float kHeight = 400.0F;
    rt::RelitMesh hall;
    add_face(&hall, {.corner = {-200.0F, 0.0F, -200.0F}, .across = {400.0F, 0.0F, 0.0F}, .up = {0.0F, 0.0F, 400.0F}}, 4);
    hall.id = kCpuIds + 12;
    rt::RelitMesh fitting; // (a panel facing down, drawn full-bright)
    add_face(&fitting, {.corner = {-20.0F, kHeight, -20.0F}, .across = {0.0F, 0.0F, 40.0F}, .up = {40.0F, 0.0F, 0.0F}}, 1);
    fitting.id = kCpuIds + 13;
    fitting.colours.assign(fitting.positions.size(), 0xFF808080U);
    const std::vector<rt::RelitMesh> meshes{hall, fitting};
    CpuTracer cpu(meshes);
    const rt::PlayBounds bounds{.known = true, .low = {-300.0F, -10.0F, -300.0F}, .high = {300.0F, kHeight + 10.0F, 300.0F}};
    const rt::RelitLamp node{.position = {0.0F, kHeight - 30.0F, 0.0F}, .light = {1.0F, 0.9F, 0.8F}, .core = 10.0F,
                             .reach = 200.0F, .kind = rt::EmitterKind::kPoint, .game_light = 0x1234U, .game_on = 1.0F};
    rt::RelitLamp night = node;
    night.game_on = 0.0F;
    std::vector<rt::RelitLamp> on{node};
    std::vector<rt::RelitLamp> off{night};
    (void)rt::relit_fixture_owners(&on, bounds, meshes, {}, cpu);
    (void)rt::relit_fixture_owners(&off, bounds, meshes, {}, cpu);
    tally->check(on.size() == 1 && on.at(0).on_fitting && off.size() == 1 && !off.at(0).on_fitting,
                 text::format("a light node on in the bake takes the fitting drawn lit over it (%s); one off then stays at "
                              "its place (%s)",
                              on.size() == 1 && on.at(0).on_fitting ? "taken" : "not taken",
                              off.size() == 1 && off.at(0).on_fitting ? "taken" : "kept"));
}

// (round LAMPS5 - what glows is what lights) A surface drawn in a shaded texture is paint for every fixture - no lamp,
// no light's head, a card drawn near it or not; one drawn unshaded or with a pool under it stays a lamp's. Identical
// fixtures - one mesh placed again, moved and turned - are told apart from a mesh that only looks like it.
void check_lamps5(Tally* tally)
{
    rt::RelitLamp stripe; // (a half pipe's white stripe: lamp texels, shaded like the ramp, a card drawn near it)
    stripe.kind = rt::EmitterKind::kTextured;
    stripe.marked = true;
    stripe.position = {0.0F, 100.0F, 0.0F};
    stripe.core = 10.0F;
    rt::RelitLamp lens = stripe; // (a lamp's lens drawn lit)
    lens.unshaded = true;
    rt::RelitLamp pane = stripe; // (a lantern's pane with its pool under it)
    pane.pools = {0.5F};
    rt::RelitLamp bulb = stripe; // (a self-lit bulb - its own colours bright)
    bulb.kind = rt::EmitterKind::kSelfLit;
    tally->check(rt::painted_surface(stripe) && !rt::painted_surface(lens) && !rt::painted_surface(pane) &&
                     !rt::painted_surface(bulb),
                 "a shaded texture is paint whatever marks it; drawn unshaded, with a pool under it, or self-lit it is not");
    rt::RelitLamp node{.position = {0.0F, 120.0F, 0.0F}, .light = {1.0F, 1.0F, 1.0F}, .core = 10.0F, .reach = 300.0F,
                       .kind = rt::EmitterKind::kPoint, .game_light = 0x5555U, .game_on = 1.0F};
    std::vector<rt::RelitLamp> paint_only{stripe, node};
    std::vector<rt::RelitLamp> with_lens{stripe, lens, node};
    with_lens[1].position = {0.0F, 200.0F, 0.0F}; // (further than the stripe)
    const std::size_t on_paint = rt::relit_adopt_game_lights(&paint_only);
    const std::size_t on_lens = rt::relit_adopt_game_lights(&with_lens);
    tally->check(on_paint == 0 && on_lens == 1 && with_lens[1].game_light == 0x5555U,
                 text::format("a light node takes no painted stripe as its head (%zu taken), the lens beyond it instead (%s)",
                              on_paint, with_lens[1].game_light == 0x5555U ? "taken" : "not taken"));
    // the twins: a fitting, its copy moved and turned a quarter, a mesh of the same counts and colours with a vertex off,
    // and the fitting again in another colour
    rt::RelitMesh fitting;
    add_face(&fitting, {.corner = {0.0F, 300.0F, 0.0F}, .across = {120.0F, 0.0F, 0.0F}, .up = {0.0F, -10.0F, 30.0F}}, 2);
    fitting.colours.assign(fitting.positions.size(), 0xFF808080U);
    rt::RelitMesh copy = fitting;
    const rt::Vec3 shift{500.0F, 0.0F, -200.0F};
    for (rt::Vec3& at : copy.positions) {
        at = rt::plus(rt::Vec3{-rt::z_of(at), rt::y_of(at), rt::x_of(at)}, shift); // (a quarter turn about +y, moved)
    }
    rt::RelitMesh bent = copy;
    bent.positions.at(4) = rt::plus(bent.positions.at(4), rt::Vec3{0.0F, 3.0F, 0.0F});
    rt::RelitMesh grey = fitting;
    grey.colours.assign(grey.positions.size(), 0xFF404040U);
    const std::vector<rt::RelitMesh> meshes{fitting, copy, bent, grey};
    const std::vector<uint64_t> looks{7, 7, 7, 7};
    std::vector<rt::TwinTransform> turns;
    const std::vector<uint32_t> classes = rt::relit_twin_classes(meshes, looks, &turns);
    const rt::Vec3 moved = rt::relit_twin_point(turns.at(1), fitting.positions.at(5));
    const rt::Vec3 apart = rt::minus(moved, copy.positions.at(5));
    const std::vector<uint64_t> other_looks{7, 8, 7, 7};
    const std::vector<uint32_t> other = rt::relit_twin_classes(meshes, other_looks);
    tally->check(classes.at(0) != rt::kNoTwin && classes.at(0) == classes.at(1) && classes.at(2) == rt::kNoTwin &&
                     classes.at(3) == rt::kNoTwin && rt::dot(apart, apart) < 0.01F && other.at(1) == rt::kNoTwin,
                 text::format("identical fixtures: the copy moved and turned is the fitting's twin (classes %u %u), a "
                              "vertex off or another colour is not (%u %u), another texture is not (%u); a point of the "
                              "fitting lands on the copy's (%.3f units off)",
                              classes.at(0), classes.at(1), classes.at(2), classes.at(3), other.at(1),
                              static_cast<double>(std::sqrt(rt::dot(apart, apart)))));
}

// (round SL - the game's own lights) A light node's light becomes a lamp from the game's data alone, its head one owner
// with it; a surface of another state no light takes, and a candidate the bake can't see lit with no light at it, stay
// dark.
void check_game_lights(Tally* tally)
{
    const double unit_lux = rt::unit_illuminance();
    const rt::Rgbf sodium = rt::blackbody_colour(2050.0F);
    const auto lamp_at = [](rt::EmitterKind kind, const rt::Vec3& at, float core, const rt::Rgbf& light) {
        rt::RelitLamp lamp;
        lamp.position = at;
        lamp.core = core;
        lamp.reach = 300.0F;
        lamp.kind = kind;
        lamp.light = light;
        lamp.switch_sky = 0.01F; // (outdoors)
        return lamp;
    };
    constexpr uint32_t kNightLight = 0x1111U;
    constexpr uint32_t kDayLight = 0x2222U;
    constexpr uint32_t kBareLight = 0x3333U;
    std::vector<rt::RelitLamp> lamps{
        lamp_at(rt::EmitterKind::kTextured, {0.0F, 300.0F, 0.0F}, 10.0F, {0.8F, 0.8F, 0.8F}), // the day's glass, shown
        lamp_at(rt::EmitterKind::kTextured, {5.0F, 300.0F, 0.0F}, 10.0F, {0.9F, 0.9F, 0.9F}), // the night's glass
        lamp_at(rt::EmitterKind::kPoint, {0.0F, 290.0F, 0.0F}, 50.0F, sodium),                // the night's light
        lamp_at(rt::EmitterKind::kPoint, {0.0F, 295.0F, 0.0F}, 20.0F, rt::scaled(sodium, 0.5F)), // the day's (B 50)
        lamp_at(rt::EmitterKind::kPoint, {1000.0F, 300.0F, 0.0F}, 50.0F, sodium),             // a light, no head at it
        lamp_at(rt::EmitterKind::kSelfLit, {2000.0F, 0.0F, 0.0F}, 10.0F, {0.9F, 0.9F, 0.9F}),  // a night window, no light
        lamp_at(rt::EmitterKind::kTextured, {3000.0F, 300.0F, 0.0F}, 10.0F, {0.9F, 0.9F, 0.9F}), // a bright texture
    };
    lamps[1].other_state = true;
    lamps[0].unshaded = true; // (round LAMPS2: a lamp glass drawn lit - its own light, not a poster)
    lamps[1].unshaded = true;
    lamps[2].game_light = kNightLight;
    lamps[2].reach = 500.0F;
    lamps[3].game_light = kDayLight;
    lamps[3].reach = 200.0F;
    lamps[3].game_on = 0.5F;
    lamps[4].game_light = kBareLight;
    lamps[5].other_state = true;
    const std::size_t adopted = rt::relit_adopt_game_lights(&lamps);
    tally->check(adopted == 2 && lamps.size() == 5 && lamps[0].game_light == kDayLight && lamps[0].game_on == 0.5F &&
                     lamps[1].game_light == kNightLight && lamps[1].game_on == 0.0F && lamps[1].reach == 500.0F &&
                     lamps[1].light == sodium && lamps[2].game_light == kBareLight && lamps[3].game_light == 0U,
                 text::format("one owner: the night's light carried by the night's glass (another state's surface), the "
                              "day's by the day's glass; a light with no head at it stays a light (%zu lamps, %zu at heads)",
                              lamps.size(), adopted));
    {
        // (round FG) a night light by a shown surface - a facade's bright mortar and stone (a long row of lamp texels, as
        // Boston's window lights had taken), a wall plaque - takes neither (their brightness is the daylight look, no
        // evidence of that light) and stays the game's point light; a light card shown by day is the artists' mark and
        // is taken; a light on in the bake takes a shown surface as before
        std::vector<rt::RelitLamp> night{
            lamp_at(rt::EmitterKind::kTextured, {0.0F, 300.0F, 0.0F}, 40.0F, {0.9F, 0.9F, 0.9F}),  // a facade's texels
            lamp_at(rt::EmitterKind::kSelfLit, {600.0F, 300.0F, 0.0F}, 10.0F, {0.9F, 0.9F, 0.9F}), // a pale wall's colours
            lamp_at(rt::EmitterKind::kGlow, {1200.0F, 300.0F, 0.0F}, 10.0F, {0.9F, 0.9F, 0.9F}),   // a light card
            lamp_at(rt::EmitterKind::kTextured, {1800.0F, 300.0F, 0.0F}, 10.0F, {0.9F, 0.9F, 0.9F}), // a lamp's glass
            lamp_at(rt::EmitterKind::kPoint, {0.0F, 310.0F, 0.0F}, 50.0F, sodium),
            lamp_at(rt::EmitterKind::kPoint, {600.0F, 305.0F, 0.0F}, 50.0F, sodium),
            lamp_at(rt::EmitterKind::kPoint, {1200.0F, 305.0F, 0.0F}, 50.0F, sodium),
            lamp_at(rt::EmitterKind::kPoint, {1800.0F, 305.0F, 0.0F}, 50.0F, sodium),
        };
        night[0].shape = rt::EmitterShape::kLine;
        night[3].unshaded = true; // (the lamp's glass drawn lit)
        night[0].half_length = 500.0F;
        for (std::size_t k = 4; k < night.size(); ++k) {
            night[k].game_light = 0x100U + static_cast<uint32_t>(k);
        }
        night[7].game_on = 1.0F; // (the last on at the bake's time)
        // (round LAMPS2) a light card is never a head - its light the fixture's it marks (relit_fixture_owners): the
        // light by the card stays a point light
        const std::size_t taken = rt::relit_adopt_game_lights(&night);
        tally->check(taken == 1 && night.size() == 7 && night[0].game_light == 0U && night[1].game_light == 0U &&
                         night[2].game_light == 0U && night[3].game_light == 0x107U &&
                         night[4].kind == rt::EmitterKind::kPoint && night[4].game_light == 0x104U &&
                         night[5].kind == rt::EmitterKind::kPoint && night[5].game_light == 0x105U &&
                         night[6].kind == rt::EmitterKind::kPoint && night[6].game_light == 0x106U,
                     text::format("a night light takes no shown textured or self-lit surface (a facade's texels, a pale "
                                  "wall) nor a light card - it stays a point light; for a light on in the bake a shown "
                                  "lamp glass is taken (%zu lamps, %zu at heads)",
                                  night.size(), taken));
    }
    // what the bake knew: the night's head and the bare light off at the bake's time; the day's head on but not told
    const std::vector<rt::RelitLampTold> told{rt::RelitLampTold::kDark, rt::RelitLampTold::kOffInBake,
                                              rt::RelitLampTold::kOffInBake, rt::RelitLampTold::kOffInBake,
                                              rt::RelitLampTold::kOffInBake};
    const std::vector<float> areas{0.1F, 0.1F, 0.0F, 0.05F, 0.05F};
    std::vector<rt::Rgbf> own;
    own.reserve(lamps.size());
    for (const rt::RelitLamp& lamp : lamps) {
        own.push_back(lamp.light);
    }
    (void)rt::relit_lamp_models(lamps, told, areas, own, unit_lux);
    const rt::FixtureValues& hps = rt::fixture_values(rt::LampFixture::kSodiumStreet);
    const auto close_to = [](double got, double want) { return std::abs(got - want) <= 0.01 * want; };
    const double head_flux = 3.14159265358979 * static_cast<double>(hps.luminance) * 0.1;
    tally->check(lamps[1].source == static_cast<uint8_t>(rt::RelitLampSource::kGameLight) &&
                     lamps[1].fixture == static_cast<uint8_t>(rt::LampFixture::kSodiumStreet) &&
                     close_to(lamps[1].lumens, head_flux),
                 text::format("a night light the afternoon bake can't see: its head's fixture model, a sodium street light "
                              "%.0f lm (pi L A %.0f) - no bake evidence needed, the game's light is the evidence",
                              static_cast<double>(lamps[1].lumens), head_flux));
    const double reach_m = 300.0 / 39.37;
    const double reach_flux = std::clamp(4.0 * 3.14159265358979 * static_cast<double>(rt::kGameLightReachLux) * reach_m * reach_m,
                                         static_cast<double>(hps.least_lumens), static_cast<double>(hps.most_lumens));
    tally->check(lamps[2].source == static_cast<uint8_t>(rt::RelitLampSource::kGameLight) &&
                     lamps[2].fixture == static_cast<uint8_t>(rt::LampFixture::kSodiumStreet) &&
                     close_to(lamps[2].lumens, reach_flux),
                 text::format("a night light with no surface: a sodium street light by its colour, its flux from its own "
                              "reach (300 units: %.0f lux there) %.0f lm (%.0f)",
                              static_cast<double>(rt::kGameLightReachLux), static_cast<double>(lamps[2].lumens), reach_flux));
    {
        // a wall light's short reach: its kind's least flux, not a street light's typical
        std::vector<rt::RelitLamp> wall{lamps[2]};
        wall[0].reach = 100.0F;
        wall[0].light = sodium;
        wall[0].solved = false;
        const std::vector<rt::RelitLampTold> off{rt::RelitLampTold::kOffInBake};
        const std::vector<float> none{0.0F};
        const std::vector<rt::Rgbf> wall_own{sodium};
        (void)rt::relit_lamp_models(wall, off, none, wall_own, unit_lux);
        tally->check(close_to(wall[0].lumens, hps.least_lumens) && wall[0].lumens < lamps[2].lumens,
                     text::format("a 100-unit reach (2.5 m): its kind's least flux %.0f lm, under the 300-unit light's %.0f",
                                  static_cast<double>(wall[0].lumens), static_cast<double>(lamps[2].lumens)));
    }
    tally->check(lamps[0].source == static_cast<uint8_t>(rt::RelitLampSource::kGameLight) && lamps[0].lumens > 0.0F,
                 "the day's light at its head, on in the bake but not told: its fixture's model, at full brightness");
    {
        // one energy: a head whose drawn area is no fixture's (5 m^2 of lamp texels) shows its light's flux over it
        std::vector<rt::RelitLamp> wide{lamps[1]};
        wide[0].light = sodium;
        const std::vector<rt::RelitLampTold> off{rt::RelitLampTold::kOffInBake};
        const std::vector<float> big{5.0F};
        const std::vector<rt::Rgbf> wide_own{sodium};
        (void)rt::relit_lamp_models(wide, off, big, wide_own, unit_lux);
        const double shown = 3.14159265358979 * static_cast<double>(wide[0].luminance) * 5.0;
        tally->check(close_to(shown, wide[0].lumens) && wide[0].luminance < hps.luminance,
                     text::format("a head of 5 m^2 (no fixture's): its surface sends its light's %.0f lm (pi L A %.0f, "
                                  "%.0f cd/m^2) - not its kind's luminance over the whole area",
                                  static_cast<double>(wide[0].lumens), shown, static_cast<double>(wide[0].luminance)));
    }
    tally->check(!(lamps[3].lumens > 0.0F) && lamps[3].light == rt::Rgbf{} && !(lamps[4].lumens > 0.0F) &&
                     lamps[4].light == rt::Rgbf{},
                 "a night window no light takes, and a bright texture off in the bake with no light or glow at it: no lamp");
    // the switch: the game's brightness now, nothing else
    rt::FrameRecord record;
    record.game_lights.push_back({.owner = kNightLight, .strength = 1.0F});
    record.game_lights.push_back({.owner = kBareLight, .strength = 0.0F});
    tally->check(rt::game_light_now(record, kNightLight) == 1.0F && rt::game_light_now(record, kBareLight) == 0.0F &&
                     rt::game_light_now(record, kDayLight) == 0.0F,
                 "the game's lights switched by the game: on at its brightness, a light it never turns on (Brightness 0, "
                 "no script) off, a light it never made off");
}

// (round LV) Data made with other geometry settings: a level baked with smoothing on (or building relief) and played
// with it off - or the other way round - found every smoothed mesh "not in the data" (Boston: 546 meshes, 88 % of the
// level's vertices matched, under the 95 % line - the level back to the original's lighting). Each mesh is also keyed
// by the mesh as the level's file gives it: its file's vertices take the data's own, the vertices the load's passes
// made their sources' blend.
void check_geometry_settings(Tally* tally)
{
    // the file's quad (a strip 0 1 2 3: triangles 0 1 2 and 2 1 3 - the odd one turned back)
    rt::RelitMesh file;
    file.positions = {{0.0F, 0.0F, 0.0F}, {100.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 100.0F}, {100.0F, 0.0F, 100.0F}};
    file.triangles = {{0, 1, 2}, {2, 1, 3}};
    // ... smoothed at load: two vertices more (an edge's middle, a point inside the first triangle), new triangles; the
    // file's still first, its triangles kept as the bake's evidence
    rt::RelitMesh smoothed = file;
    smoothed.positions.push_back({50.0F, 2.0F, 0.0F});
    smoothed.positions.push_back({33.0F, 1.0F, 33.0F});
    smoothed.triangles = {{0, 4, 5}, {4, 1, 5}, {5, 1, 2}, {0, 5, 2}, {2, 1, 3}};
    smoothed.baked_triangles = file.triangles;
    smoothed.file_vertices = 4;
    smoothed.made = {{.from = {0, 1, 1}, .weight = {0.5F, 0.5F, 0.0F}, .count = 3},
                     {.from = {0, 1, 2}, .weight = {1.0F / 3.0F, 1.0F / 3.0F, 1.0F / 3.0F}, .count = 3}};
    tally->check(rt::relit_mesh_content(file) != rt::relit_mesh_content(smoothed) &&
                     rt::relit_mesh_original(file) == rt::relit_mesh_original(smoothed),
                 "a smoothed mesh: another content than the file's (not found by it - the cause), the same original key");
    // the data the bake made for the file's mesh (smoothing off): each vertex its own parts, lamp links, vertices 0 and 1
    // a lamp's surface
    rt::RelitDataMesh baked_flat{.content = rt::relit_mesh_content(file),
                                 .original = rt::relit_mesh_original(file),
                                 .file_vertices = 4};
    for (std::size_t vi = 0; vi < 4; ++vi) {
        const auto f = static_cast<float>(vi);
        rt::RelitVertex v;
        v.sun_baked = 0.1F * f;
        v.sky = 0.2F + (0.1F * f);
        v.tint = {0.1F * (f + 1.0F), 0.5F, 0.2F};
        v.lamp = {f, 0.0F, 0.0F};
        baked_flat.vertices.push_back(v);
    }
    baked_flat.links.first = {0, 1, 2, 2, 2};
    baked_flat.links.links = {{.lamp = 0, .weight = 0.4F}, {.lamp = 0, .weight = 0.8F}};
    baked_flat.emitting = {{.vertex = 0, .lamp = 0}, {.vertex = 1, .lamp = 0}};
    rt::RelitDataMesh for_smoothed;
    const bool made = rt::relit_data_for_geometry(smoothed, baked_flat, &for_smoothed);
    const auto close = [](float a, float b) { return std::fabs(a - b) < 1e-5F; };
    bool own_kept = made && for_smoothed.vertices.size() == 6;
    for (std::size_t vi = 0; own_kept && vi < 4; ++vi) {
        own_kept = core::at(for_smoothed.vertices, vi).sky == core::at(baked_flat.vertices, vi).sky &&
                   core::at(for_smoothed.vertices, vi).tint == core::at(baked_flat.vertices, vi).tint;
    }
    const bool middle = made && close(for_smoothed.vertices.at(4).sky, 0.25F) &&
                        close(std::get<0>(for_smoothed.vertices.at(4).tint), 0.15F) &&
                        close(for_smoothed.vertices.at(5).sky, 0.3F) &&
                        close(std::get<0>(for_smoothed.vertices.at(5).lamp), 1.0F);
    const bool links = made && for_smoothed.links.first.size() == 7 && for_smoothed.links.first.at(5) == 3 &&
                       for_smoothed.links.first.at(4) == 2 && close(for_smoothed.links.links.at(2).weight, 0.6F) &&
                       for_smoothed.links.first.at(6) == 4 && close(for_smoothed.links.links.at(3).weight, 0.4F);
    std::vector<uint32_t> emitting;
    for (const rt::RelitEmitting& e : for_smoothed.emitting) {
        emitting.push_back(e.vertex);
    }
    tally->check(own_kept && middle && links && emitting == std::vector<uint32_t>{0, 1, 4},
                 "data made with smoothing off, the game smoothing: the file's 4 vertices the data's, the edge's middle "
                 "and the inner point their sources' blend (sky 0.25 / 0.30, lamp links 0.6 / 0.4), the lamp's surface "
                 "the edge between its two vertices, not the point that has a third");
    // the other way: data made with smoothing on, the game without - the file's vertices the data's first
    rt::RelitDataMesh baked_smooth{.content = rt::relit_mesh_content(smoothed),
                                   .original = rt::relit_mesh_original(smoothed),
                                   .file_vertices = 4,
                                   .vertices = for_smoothed.vertices,
                                   .links = for_smoothed.links,
                                   .emitting = for_smoothed.emitting};
    rt::RelitDataMesh for_file;
    const bool back = rt::relit_data_for_geometry(file, baked_smooth, &for_file);
    tally->check(back && for_file.vertices.size() == 4 && for_file.vertices.at(3).sky == baked_flat.vertices.at(3).sky &&
                     for_file.links.first == baked_flat.links.first && for_file.emitting.size() == 2,
                 "data made with smoothing on, the game not smoothing: the file's 4 vertices the data's, its lamp links and "
                 "surface (the made vertex's dropped)");
    // a made vertex with no sources (the water's grid) or another file mesh: not used
    rt::RelitMesh unsourced = smoothed;
    unsourced.made.at(1).count = 0;
    rt::RelitMesh other = file;
    other.positions.at(3) = {100.0F, 0.0F, 101.0F};
    rt::RelitDataMesh refused;
    tally->check(!rt::relit_data_for_geometry(unsourced, baked_flat, &refused) &&
                     rt::relit_mesh_original(other) != rt::relit_mesh_original(file),
                 "a made vertex without sources refused; a file mesh moved by a unit another original key");
    // the data file keeps the original keys (v18)
    rt::RelitLevelData level;
    level.scene = 0x1234U;
    level.verdict = rt::RelitVerdict::kRelit;
    level.lamp_list = {rt::RelitLamp{}}; // (the links' and the surface's lamp 0)
    level.lamps = 1;
    level.meshes = {baked_smooth};
    rt::RelitLevelData read;
    std::string why;
    tally->check(rt::read_relit_data(rt::write_relit_data(level), &read, &why) && read.meshes.size() == 1 &&
                     read.meshes.front().original == baked_smooth.original && read.meshes.front().file_vertices == 4,
                 "the data file keeps each mesh's original key and file vertices" + (why.empty() ? "" : " (" + why + ")"));
}

void run_checks(render::Gpu& gpu, const Options& options, Tally* tally)
{
    check_geometry_settings(tally);
    check_game_lights(tally);
    check_fitting_heads(tally);
    check_fixture_owners(tally);
    check_lamps3(tally);
    check_lamps4(tally);
    check_lamps5(tally);
    check_round_l(tally);
    check_data_bounce(tally);
    check_lamp_solve(tally);
    check_indoor_lamps(tally);
    check_object_tints(tally);
    check_baked_shadow(tally);
    check_local_across(tally);
    {
        Scene uneven;
        uneven.sun = unit(kSunToward);
        check_uneven_fit(uneven, tally);
        check_coloured_fit(uneven, tally);
        check_bounce_anchor(tally);
        check_unbaked_casters(uneven, tally);
        check_made_vertices(uneven, tally);
    }
    rt::RayTracing* const backend = rt::ray_tracing();
    tally->check(backend != nullptr && backend->available(), "the ray tracing backend is installed");
    if (backend == nullptr) {
        return;
    }
    Scene scene;
    scene.sun = unit(kSunToward);
    scene.level = make_level();
    const auto bake_start = std::chrono::steady_clock::now();
    scene.truth = bake(&scene.level, {.toward = scene.sun, .light = kSunLight}, scene.params);
    text::print("  (the bake on the processor: %.0f ms)\n", milliseconds_since(bake_start));
    std::size_t lamp_shaded = 0;
    for (std::size_t vertex = 0; vertex < core::at(scene.level.meshes, kGround).positions.size(); ++vertex) {
        lamp_shaded += luma(core::at(core::at(scene.level.lamps, kGround), vertex)) > kLampShadedLeast &&
                               core::at(core::at(scene.truth, kGround), vertex).sun == 0.0F
                           ? 1
                           : 0;
    }
    tally->check(lamp_shaded >= kLampShadedVertices,
                 text::format("the lamp lights %zu ground vertices in the building's shadow", lamp_shaded));

    // the level on the device
    std::vector<DeviceMesh> device(scene.level.meshes.size());
    bool made = true;
    for (std::size_t mesh = 0; mesh < scene.level.meshes.size(); ++mesh) {
        made = made && make_device_mesh(gpu, &core::at(scene.level.meshes, mesh), &core::at(device, mesh));
    }
    tally->check(made, "the level's meshes made and registered");
    if (made) {
        for (uint64_t number = 1; number <= kWarmFrames; ++number) { // (a few frames: the BLASes built and compacted)
            frame(gpu, device, number);
        }
        std::vector<rt::RelitVertices> light;
        check_traced(scene, *backend, tally, &light);
        const std::vector<rt::RelitVertices> traced_light = light; // (the lamps' term's check starts from it)
        rt::RelitModel model = rt::fit_relit_model(scene.level.meshes, light, scene.sun);
        check_model(model, tally);
        rt::decompose_relit(scene.level.meshes, {}, scene.params, &model, &light);
        check_tints(scene, light, tally);
        rt::relit_to_unit(&model, light, {}); // (lighting round A2: the albedos, the light in the global unit)
        check_unit(scene, model, light, tally);
        check_furnace(tally); // (lighting round A2)
        check_ceiling_panel(tally); // (lighting round A3)
        check_lamp_evidence(tally); // (round U0b LIGHT COLOUR)
        check_asked(gpu, device, scene, *backend, light, tally); // (added for the relit mode's moving light)
        check_bake_sun(scene, model, light, tally);
        check_counted_once(scene, model, light, tally); // (added by the light energy audit)
        check_moved(scene, model, *backend, &light, tally);
        check_sunless(scene, light, *backend, tally);
        check_lamp_term(scene, traced_light, *backend, tally); // (the offline relit data)
        check_data_file(scene, model, light, tally);
        check_level_list(tally);
        if (options.perf) {
            run_perf(gpu, scene, *backend);
            frame(gpu, device, kAfterPerfFrame);
        }
    }
    for (DeviceMesh& mesh : device) {
        release_device_mesh(gpu, &mesh);
    }
    frame(gpu, {}, kLastFrame);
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

int run(const Options& options, SDL_Window* window)
{
    render::vulkan::set_context_options({.validation = options.validation,
                                         .device_index = options.device,
                                         .on_message = print_line,
                                         .ray_tracing = true},
                                        window);
    render::GpuContext& context = render::vulkan::gpu_context();
    render::Gpu& gpu = render::vulkan::gpu();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return render::vulkan::loader_version() == 0 ? 2 : 1;
    }
    const render::vulkan::Backend& state = render::vulkan::backend();
    const bool layer_on = state.context.validation_on();
    text::print("validation layer: %s\n", layer_on ? "on" : "off (not installed, or not asked for)");
    context.configure({.width = kWindowWidth,
                       .height = kWindowHeight,
                       .windowed = true,
                       .vsync = false,
                       .samples = 0,
                       .sample_quality = 0,
                       .colour_format = value::kFormatX8R8G8B8,
                       .depth_format = value::kFormatD24X8});
    const long made = context.create_device(
        {.width = kWindowWidth, .height = kWindowHeight, .hardware_vertices = true, .samples = 0, .sample_quality = 0});
    if (made != value::kResultOk) {
        text::print("create_device failed (%ld)\n", made);
        context.shutdown();
        return 1;
    }
    context.mark_ready();
    text::print("device: %s\n", context.adapter().description.data());
    if (!state.context.ray_tracing_enabled()) {
        text::print("this device has no ray tracing (VK_KHR_acceleration_structure + VK_KHR_ray_query)\n");
        context.shutdown();
        return 2;
    }
    Tally tally;
    run_checks(gpu, options, &tally);
    context.shutdown();
    tally.check(rt::ray_tracing() == nullptr && state.memory.statistics().total.statistics.allocationCount == 0,
                "the device shut down: the backend uninstalled, nothing left allocated");
    tally.check(validation_messages() == 0, text::format("validation messages: %d%s", validation_messages(),
                                                         layer_on ? "" : " (the layer wasn't on)"));
    text::print("%d checks passed, %d failed\n", tally.passed, tally.failed);
    return tally.failed == 0 ? 0 : 1;
}

// (round U0 COLOUR) --lamps <file.relit> [--near x,y,z]: a level's relit data's lamps by their colour - each shining
// lamp's light as r / g / b shares (each channel over their sum), where its light came from (the bake's solve or its
// fixture's model), its fixture's colour temperature's blackbody shares beside it, and the light model's own colours
// (the bake's sun a, sky b, bounce g, lamps c). With --near, sorted by their light at that point (flux / distance^2).
// No device: the data read as the game reads it.
std::array<double, 3> colour_shares(const Rgbf& colour)
{
    const double sum = static_cast<double>(std::get<0>(colour)) + std::get<1>(colour) + std::get<2>(colour);
    if (!(sum > 0.0)) {
        return {};
    }
    return {std::get<0>(colour) / sum, std::get<1>(colour) / sum, std::get<2>(colour) / sum};
}

int list_lamps(const Options& options)
{
    std::ifstream file(options.lamps, std::ios::binary);
    if (!file) {
        text::print("can't open %s\n", options.lamps.c_str());
        return 1;
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    rt::RelitLevelData data;
    std::string why;
    if (!rt::read_relit_data(bytes, &data, &why)) {
        text::print("not relit data of this version: %s\n", why.c_str());
        return 1;
    }
    const auto put = [](const char* what, const Rgbf& colour) {
        const std::array<double, 3> share = colour_shares(colour);
        text::print("  model %-6s %.4f %.4f %.4f  share %.3f / %.3f / %.3f\n", what, static_cast<double>(std::get<0>(colour)),
                    static_cast<double>(std::get<1>(colour)), static_cast<double>(std::get<2>(colour)), std::get<0>(share),
                    std::get<1>(share), std::get<2>(share));
    };
    text::print("%s: scene %08x, verdict %s, %zu lamps\n", options.lamps.c_str(), data.scene, rt::relit_verdict_name(data.verdict),
                data.lamp_list.size());
    put("sun a", data.model.sun);
    put("sky b", data.model.sky);
    put("bounce g", data.model.bounce);
    put("lamps c", data.model.lamps);
    struct Row {
        std::size_t index = 0;
        double weight = 0.0; // its light at --near (lm / m^2 of distance), else its flux
        double distance = 0.0;
    };
    constexpr double kMetresPerUnit = 1.0 / 39.37;
    std::vector<Row> rows;
    std::array<double, 4> by_flux{}; // r, g, b x lumens and the lumens (shining lamps)
    std::array<double, 4> solved_flux{};
    for (std::size_t li = 0; li < data.lamp_list.size(); ++li) {
        const rt::RelitLamp& lamp = core::at(data.lamp_list, li);
        if (!(luma(lamp.light) > 0.0F)) {
            continue;
        }
        const std::array<double, 3> share = colour_shares(lamp.light);
        const bool solved = lamp.source == static_cast<uint8_t>(rt::RelitLampSource::kSolved);
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(by_flux, ch) += core::at(share, ch) * lamp.lumens;
            if (solved) {
                core::at(solved_flux, ch) += core::at(share, ch) * lamp.lumens;
            }
        }
        std::get<3>(by_flux) += lamp.lumens;
        if (solved) {
            std::get<3>(solved_flux) += lamp.lumens;
        }
        Row row{.index = li, .weight = lamp.lumens};
        if (options.has_point) {
            const Vec3 apart = rt::minus(lamp.position, Vec3{std::get<0>(options.point), std::get<1>(options.point),
                                                             std::get<2>(options.point)});
            row.distance = std::sqrt(static_cast<double>(rt::dot(apart, apart))) * kMetresPerUnit;
            row.weight = lamp.lumens / std::max(row.distance * row.distance, 1.0);
        }
        rows.push_back(row);
    }
    std::ranges::sort(rows, [](const Row& a, const Row& b) { return a.weight > b.weight; });
    const auto mean_line = [](const char* what, const std::array<double, 4>& sum) {
        const double total = std::get<3>(sum);
        if (total > 0.0) {
            text::print("  %s (flux-weighted shares): %.3f / %.3f / %.3f over %.0f lm\n", what, std::get<0>(sum) / total,
                        std::get<1>(sum) / total, std::get<2>(sum) / total, total);
        }
    };
    mean_line("every shining lamp", by_flux);
    mean_line("the solved lamps", solved_flux);
    text::print("  idx  source                  fixture              K      lm        share r/g/b          fixture's K: r/g/b%s\n",
                options.has_point ? "   m away" : "");
    std::array<double, 4> near_sum{};
    for (std::size_t k = 0; k < rows.size() && k < 40; ++k) {
        const Row& row = core::at(rows, k);
        const rt::RelitLamp& lamp = core::at(data.lamp_list, row.index);
        const std::array<double, 3> share = colour_shares(lamp.light);
        const rt::LampFixture fixture = static_cast<rt::LampFixture>(lamp.fixture);
        const float fixture_kelvin = rt::fixture_values(fixture).kelvin;
        const std::array<double, 3> body =
            fixture_kelvin > 0.0F ? colour_shares(rt::blackbody_colour(fixture_kelvin)) : std::array<double, 3>{};
        text::print("  %4zu %-23s %-20s %5.0f %9.0f  %.3f / %.3f / %.3f  %5.0f: %.3f / %.3f / %.3f",
                    row.index, rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                    std::string(rt::fixture_name(fixture)).c_str(), static_cast<double>(lamp.kelvin),
                    static_cast<double>(lamp.lumens), std::get<0>(share), std::get<1>(share), std::get<2>(share),
                    static_cast<double>(fixture_kelvin), std::get<0>(body), std::get<1>(body), std::get<2>(body));
        if (options.has_point) {
            text::print("  %7.1f", row.distance);
        }
        text::print("\n");
    }
    for (const Row& row : rows) {
        const std::array<double, 3> share = colour_shares(core::at(data.lamp_list, row.index).light);
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(near_sum, ch) += core::at(share, ch) * row.weight;
        }
        std::get<3>(near_sum) += row.weight;
    }
    if (options.has_point) {
        mean_line("at the point (flux / distance^2-weighted)", near_sum);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const Options options = read_options(std::span(argv, static_cast<size_t>(argc)));
    if (!options.lamps.empty()) {
        return list_lamps(options);
    }
    text::print("thug2_vulkan_rt_relit_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
    if (!render::vulkan::open_loader()) {
        text::print("no Vulkan loader (vulkan-1.dll) for this process\n");
        return 2;
    }
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        text::print("SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const int position = window_position(options.display);
    SDL_Window* window = SDL_CreateWindow("thug2 Vulkan relit check", kWindowWidth, kWindowHeight,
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
