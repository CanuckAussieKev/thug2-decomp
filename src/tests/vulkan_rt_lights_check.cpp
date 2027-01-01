// NOT ORIGINAL - thug2_vulkan_rt_lights_check.exe: the night lighting ([Graphics] rt_lights - gpu_vulkan/
// vulkan_rt_lights.h, engine/gfx/rt_lights.h) tried on this machine against references worked out on the processor.
// Everything goes through the installed render::rt::RayTracing (R2's acceleration structures and geometry table, R3's
// material table), as render_pc's frame record feeds it.
//
// First the light sources on the processor alone: the emitters' clustering (a lamp of many triangles is one light, two
// lamps apart are two, a glow's flat pool lifted, a self-lit pool left out, a dark level's rule), the falloff's values,
// the frustum test and the view's selection (a lamp behind the camera left out, the most important first, the cap).
// Then the scene: a dark floor and a box standing on it (drawn darker than their albedo: "the bake at night"), a lamp
// beside the box - the frame record's point light, or the level's emitter - and the pass through the listener, as
// draw_viewport runs it. The processor answers each pixel from the camera's own position and lens: the surface it sees,
// each lamp's light there (colour x intensity x falloff x N.L), whether the shadow ray from it (started off the surface
// as the pass does, stopped the lamp's size short) is blocked by the box:
//   - "clear-cut" pixels (their 5x5 neighbourhood on the same face, every lamp's visibility the same, no two lamps
//     nearly tied for the last traced place) must be the drawn
//     colour + strength x linear albedo x light (round F: added - the screen retired) within 2 per channel (one
//     sample) / 3 (four, resolved);
//   - the floor has a lit part and a part in the box's shadow (both a few hundred pixels);
//   - a red-textured lamp (an emitter whose material's texture is red) lights the floor red (its texture's mean);
//   - two lamps, one traced (rt_lights_shadowed=1): the other's light in the share of the traced one's that got through;
//   - (round SHEETS) a strip 1 - 2 pixels wide (a thin post, a lamp in front of it): lit by its own face (the camera
//     ray's triangle - vulkan_rt_scene.h camera_face), not by the floor's round it; (round PANES) the same where the
//     rays' drawn rule leaves the post out (a cut-out for the rays, alpha 0.38 under its 0.5) - the depth's triangle;
//   - (added for the cut-outs) the box made an alpha-tested caster: its texels' alpha 0 - the lamp's light goes through
//     it (no floor shadowed, as without it); alpha 255 - shadowed as the solid box;
//   - rt_lights off, or no lamp in view: every pixel exactly as drawn (no pass);
//   - many lamps (49 over the floor): as the processor's, their sum held under the knee, no floor pixel burnt white;
//   - (added by the volumetric light) the lamp in the air: rt_fog's haze (no level fog, no sun) lit by the lamps' set -
//     after still frames every half-resolution texel's light against the processor's march of the lamp's light through
//     the haze (its phase, its falloff, the box's shadow): texels whose rays cross the box's shadow behind it as dark as
//     the shadowed march says and darker than the unshadowed one (the lamp's cone of light in the air cut by the box),
//     the lit ones as the march says;
//   - (round NK) the night air's grain: 16 lamps in the misty street air at night, the camera still - the history's
//     frame-to-frame deviation at most a 30-frame average's of the marches, its mean the marches'.
// Each lamp's light falls off from its core (rt_lights.h light_falloff): a point light's a tenth of its reach, an
// emitter's a disc of its area - a street-wide glow lights a pool, not the street.
//   thug2_vulkan_rt_lights_check [--device N] [--display N] [--no-validation] [--perf]
// --perf: then frames with 64 lamps in view, the pass's device time printed (its own log line, every 600 passes).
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
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/parse_number.h"
#include "base/maths/view_transforms.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/draft/light_cards.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_dev.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_emission_map.h"
#include "engine/gfx/texel_decode.h"
#include "engine/gfx/rt_light_list.h"
#include "engine/gfx/rt_material_table.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/draft/rt_relit.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_surface_class.h"
#include "engine/gfx/rt_volume_light.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_denoise.h"
#include "gpu_vulkan/vulkan_front_layer.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_prepared_draw.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "gpu_vulkan/vulkan_restir_gi.h"
#include "gpu_vulkan/vulkan_rt_fog.h"
#include "gpu_vulkan/vulkan_rt_lights.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_rt_shadows.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "platform/run_log.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

using render::GpuSurface;
namespace value = render::gpu_value;
namespace rt = render::rt;
namespace brdf = render::rt::brdf;
using Vec3 = std::array<double, 3>;
using Rgb = std::array<double, 3>;

constexpr int kWindowWidth = 320;
constexpr int kWindowHeight = 240;
constexpr uint32_t kTargetWidth = 320;
constexpr uint32_t kTargetHeight = 240;
constexpr int kColumns = static_cast<int>(kTargetWidth);
constexpr int kRows = static_cast<int>(kTargetHeight);
constexpr int kBitsPerByte = 8;
constexpr uint32_t kFvfColour = 0x042;   // XYZ | DIFFUSE (the raster draws)
constexpr uint32_t kFvfTextured = 0x142; // XYZ | DIFFUSE | TEX1 (the meshes the rays see)
constexpr uint32_t kTexturedStride = 24; // the position, the colour at 12, the uv at 16
constexpr uint32_t kTexturedColour = 12;
constexpr uint32_t kTexturedUv = 16;
constexpr uint32_t kGrey = 0x80808080U;
constexpr uint32_t kClearColour = 0xFF102030;
constexpr float kNearZ = 2.0F;
constexpr float kFarZ = 2000.0F;
constexpr double kHalfFovTan = 0.57735026918962576; // tan 30 degrees: a 60-degree horizontal field of view
constexpr double kNoHit = std::numeric_limits<double>::infinity();
constexpr std::size_t kNoSurface = 0;
constexpr std::size_t kPixelBytes = 4;
constexpr double kByteRange = 255.0;
constexpr double kOffsetScale = 1.0; // (the pass's shadow rays' start offset)
constexpr float kStrength = 1.5F;
constexpr int kClearCut = 2;
constexpr int kTolerance = 2;
constexpr int kToleranceSampled = 3;
constexpr int kMinLit = 300;
constexpr int kMinShadowed = 200;
constexpr uint32_t kWorldOpaque = rt::kWorld | rt::kOpaque | rt::kCastsShadow;
constexpr uint32_t kTextureSide = 2;
constexpr uint32_t kRedTexel = 0xFFFF2020U;

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
    bool perf = false; // --perf: 620 frames with 64 lamps in view, the pass's device time logged
};

Options read_options(std::span<char*> arguments)
{
    Options options;
    for (size_t i = 1; i < arguments.size(); ++i) {
        const std::string_view argument = core::at(arguments, i);
        const bool has_value = i + 1 < arguments.size();
        if (argument == "--perf") {
            options.perf = true;
        } else if (argument == "--no-validation") {
            options.validation = false;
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
Vec3 normalised(const Vec3& v)
{
    const double length = std::hypot(x_of(v), y_of(v), z_of(v));
    return {x_of(v) / length, y_of(v) / length, z_of(v) / length};
}
double dot(const Vec3& one, const Vec3& other)
{
    return (x_of(one) * x_of(other)) + (y_of(one) * y_of(other)) + (z_of(one) * z_of(other));
}
Vec3 cross(const Vec3& one, const Vec3& other)
{
    return {(y_of(one) * z_of(other)) - (z_of(one) * y_of(other)), (z_of(one) * x_of(other)) - (x_of(one) * z_of(other)),
            (x_of(one) * y_of(other)) - (y_of(one) * x_of(other))};
}
Vec3 step(const Vec3& from, const Vec3& along, double scale)
{
    return {x_of(from) + (x_of(along) * scale), y_of(from) + (y_of(along) * scale), z_of(from) + (z_of(along) * scale)};
}
Vec3 minus(const Vec3& one, const Vec3& other) { return step(one, other, -1.0); }
double length_of(const Vec3& v) { return std::hypot(x_of(v), y_of(v), z_of(v)); }
std::array<float, 3> floats(const Vec3& v)
{
    return {static_cast<float>(x_of(v)), static_cast<float>(y_of(v)), static_cast<float>(z_of(v))};
}

// (round LAMPS6 - no lamp, no light) The game's frame record point lights (its light nodes) light nothing, so a case's
// `points` are the level's own analytic lamps (a level without relit data: no surface owns them): the light's colour's
// brightest channel its intensity, its radius its reach, point_core its core; no switch known - lamp_on's open-sky rule.
rt::Emitter point_lamp(const rt::Light& light)
{
    const float brightest = std::max({std::get<0>(light.colour), std::get<1>(light.colour), std::get<2>(light.colour)});
    const float inverse = brightest > 0.0F ? 1.0F / brightest : 0.0F;
    return {.position = light.position,
            .size = 0.0F,
            .colour = {std::get<0>(light.colour) * inverse, std::get<1>(light.colour) * inverse,
                       std::get<2>(light.colour) * inverse},
            .intensity = brightest,
            .reach = light.radius,
            .material = 0,
            .kind = rt::EmitterKind::kPoint,
            .core = rt::point_core(light.radius)};
}

// The level's emitters a case set itself, and the level this file made of them with its points (see use_points).
struct CaseLamps {
    std::shared_ptr<const rt::LevelEmitters> made;
    rt::LevelEmitters base;
};
CaseLamps& case_lamps()
{
    static CaseLamps lamps;
    return lamps;
}

// A frame's `points` as the level's lamps: beside the emitters the case set (none where the level is solved - its
// solved lamps are its lights), installed when they differ from what is there.
void use_points(std::span<const rt::Light> points)
{
    constexpr float kLeastColour = 1.0e-3F; // (a light whose brightest channel is under this: none)
    CaseLamps& own = case_lamps();
    const std::shared_ptr<const rt::LevelEmitters> now = rt::level_emitters();
    if (now == nullptr || now != own.made) {
        own.base = now != nullptr ? *now : rt::LevelEmitters{};
        own.made = nullptr;
    }
    rt::LevelEmitters level = own.base;
    if (!level.solved) {
        for (const rt::Light& light : points) {
            const rt::Emitter lamp = point_lamp(light);
            if (light.kind == rt::Light::Kind::kPoint && light.radius > 0.0F && lamp.intensity > kLeastColour) {
                level.emitters.push_back(lamp);
            }
        }
    }
    const std::vector<rt::Emitter>& there = own.made != nullptr ? own.made->emitters : own.base.emitters;
    const bool same = there.size() == level.emitters.size() &&
                      std::ranges::equal(there, level.emitters, [](const rt::Emitter& one, const rt::Emitter& other) {
                          return one.position == other.position && one.colour == other.colour &&
                                 one.intensity == other.intensity && one.reach == other.reach;
                      });
    if (same) {
        return;
    }
    rt::set_level_emitters(std::move(level));
    own.made = rt::level_emitters();
}

// --- the light sources on the processor ----------------------------------------------------------------------------

// A quad (two triangles) of an emissive surface: its corner, its two sides.
void add_quad(std::vector<rt::EmitterTriangle>* out, const Vec3& corner, const Vec3& side, const Vec3& other,
              rt::EmitterKind kind, const std::array<float, 3>& colour)
{
    const Vec3 a = corner;
    const Vec3 b = step(corner, side, 1.0);
    const Vec3 c = step(step(corner, side, 1.0), other, 1.0);
    const Vec3 d = step(corner, other, 1.0);
    out->push_back({.corners = {floats(a), floats(b), floats(c)}, .colour = colour, .material = 7, .kind = kind});
    out->push_back({.corners = {floats(a), floats(c), floats(d)}, .colour = colour, .material = 7, .kind = kind});
}

// (round light cards - engine/gfx/draft/light_cards.h) The original's light cards laid on surfaces: a floor (a 4 x 4 grid of
// vertices, 400 units across, its texture mid grey) under a card 0.5 units over it lit by the card's light over its texture;
// the same card 20 units up - no surface's; a card standing up on it - not parallel; a card on a wall whose texture is all
// saturated (a lamp's luminous core) - none of it on the wall, but all of it on a floor. The colour word with light in it.
// The cone fit: a frustum's walls hanging from a lamp, against a flat card. No cap on the emitters (5000 lights).
void check_light_cards(Tally* tally)
{
    const auto floor_mesh = [](float y, const std::array<float, 3>& normal) {
        rt::RelitMesh mesh;
        mesh.id = 1;
        constexpr int kSide = 4;
        for (int i = 0; i < kSide; ++i) {
            for (int j = 0; j < kSide; ++j) {
                const float a = -200.0F + (static_cast<float>(i) * 400.0F / (kSide - 1));
                const float b = -200.0F + (static_cast<float>(j) * 400.0F / (kSide - 1));
                mesh.positions.push_back(normal[1] > 0.5F ? std::array<float, 3>{a, y, b} : std::array<float, 3>{a, b, y});
                mesh.normals.push_back(normal);
                mesh.colours.push_back(0xFF202020U);
            }
        }
        for (uint32_t i = 0; i + 1 < kSide; ++i) {
            for (uint32_t j = 0; j + 1 < kSide; ++j) {
                const uint32_t v = (i * kSide) + j;
                mesh.triangles.push_back({v, v + 1, v + kSide});
                mesh.triangles.push_back({v + 1, v + kSide + 1, v + kSide});
            }
        }
        return mesh;
    };
    const auto card_over = [](float lift, bool wall, uint32_t image) {
        rt::LightCards cards;
        const auto corner = [&](float a, float b) {
            return wall ? std::array<float, 3>{a, b, lift} : std::array<float, 3>{a, lift, b};
        };
        const std::array<float, 3> colour{0.5F, 0.5F, 0.5F};
        for (const auto& [p, q, r] : {std::array{std::array{-300.0F, -300.0F}, std::array{300.0F, -300.0F}, std::array{300.0F, 300.0F}},
                                      std::array{std::array{-300.0F, -300.0F}, std::array{300.0F, 300.0F}, std::array{-300.0F, 300.0F}}}) {
            cards.triangles.push_back({.corners = {corner(p[0], p[1]), corner(q[0], q[1]), corner(r[0], r[1])},
                                       .uvs = {std::array{0.0F, 0.0F}, std::array{1.0F, 0.0F}, std::array{1.0F, 1.0F}},
                                       .colours = {colour, colour, colour},
                                       .image = image,
                                       .mesh = 2});
        }
        auto grey = std::make_shared<render::texel::Image>();
        grey->width = 1;
        grey->height = 1;
        grey->texels = {{128, 128, 128, 255}};
        auto white = std::make_shared<render::texel::Image>();
        white->width = 1;
        white->height = 1;
        white->texels = {{255, 255, 255, 255}};
        cards.images = {grey, white};
        cards.surface_colours = {{1, {0.5F, 0.5F, 0.5F}}};
        return cards;
    };
    const std::array<float, 3> up{0.0F, 1.0F, 0.0F};
    const std::array<float, 3> across{0.0F, 0.0F, 1.0F};
    const auto added_on = [&](const rt::RelitMesh& mesh, const rt::LightCards& cards, rt::CardReport* report) {
        std::vector<rt::RelitVertices> light(1);
        rt::relit_normals(mesh, 1.0F, &light.front());
        const std::vector<uint8_t> card_of{0};
        const std::vector<std::vector<rt::Rgbf>> added =
            rt::card_light_on_surfaces(std::span(&mesh, 1), light, card_of, cards, 1.0F, report);
        double sum = 0.0;
        std::size_t count = 0;
        if (!added.empty()) {
            for (const rt::Rgbf& light_here : added.front()) {
                sum += light_here[1];
                ++count;
            }
        }
        return count > 0 ? sum / static_cast<double>(count) : 0.0;
    };
    rt::CardReport report;
    const rt::RelitMesh ground = floor_mesh(0.0F, up);
    // the card's light 128/255 x 0.5 = 0.251 over the texture's 0.5: 0.502 of a byte of 128 at every vertex
    const double on = added_on(ground, card_over(0.5F, false, 0), &report);
    tally->check(std::abs(on - (128.0 / 255.0)) < 0.01 && report.vertices == ground.positions.size() &&
                     report.on_surface == 2,
                 text::format("a card laid on a floor: its light over the floor's texture at each vertex (%.3f of %.3f, "
                              "%zu vertices, %zu triangles)",
                              on, 128.0 / 255.0, report.vertices, report.on_surface));
    const double lifted = added_on(ground, card_over(20.0F, false, 0), &report);
    tally->check(lifted == 0.0 && report.vertices == 0, "a card 20 units over the floor: no surface's light");
    const rt::RelitMesh wall = floor_mesh(0.0F, across);
    const double standing = added_on(ground, card_over(0.0F, true, 0), &report);
    tally->check(standing == 0.0, "a card standing on the floor (not parallel): no light on it");
    const double core_on_wall = added_on(wall, card_over(0.5F, true, 1), &report);
    const double core_on_floor = added_on(ground, card_over(0.5F, false, 1), &report);
    tally->check(core_on_wall == 0.0 && core_on_floor > 0.9,
                 text::format("a card's saturated core: the lamp on a wall (%.3f), a light pool on a floor (%.3f)",
                              core_on_wall, core_on_floor));
    tally->check(rt::colour_with_light(0xFF102030U, {0.5F, 0.25F, 4.0F}) == 0xFF5040FFU,
                 "a colour word with light in it: 64 and 32 more, held at 255");
    // a four-sided frustum hanging from a lamp 10 units over its top (radius 10 there, 60 at its foot 200 below)
    rt::RelitMesh frustum;
    for (int k = 0; k < 4; ++k) {
        const float angle = static_cast<float>(k) * 1.5707963F;
        frustum.positions.push_back({10.0F * std::cos(angle), -10.0F, 10.0F * std::sin(angle)});
        frustum.positions.push_back({60.0F * std::cos(angle), -210.0F, 60.0F * std::sin(angle)});
    }
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t top = 2 * k;
        const uint32_t next = 2 * ((k + 1) % 4);
        frustum.triangles.push_back({top, top + 1, next});
        frustum.triangles.push_back({next, top + 1, next + 1});
    }
    const rt::ConeFit cone = rt::cone_fit(frustum, {0.0F, 0.0F, 0.0F});
    rt::RelitMesh flat = ground;
    const rt::ConeFit card = rt::cone_fit(flat, {0.0F, 300.0F, 0.0F});
    tally->check(cone.fitted && cone.from > 0.0F && cone.radius_far > 1.5F * cone.radius_near && cone.residual < 0.05F &&
                     cone.gap_degrees <= 91.0F && cone.walls > 0.99F && (card.walls < 0.5F || card.gap_degrees > 120.0F),
                 text::format("a frustum hanging from a lamp: along %.0f - %.0f, radius %.0f - %.0f, misfit %.3f, gap %.0f, "
                              "walls %.2f; a flat card under a lamp: walls %.2f",
                              static_cast<double>(cone.from), static_cast<double>(cone.to),
                              static_cast<double>(cone.radius_near), static_cast<double>(cone.radius_far),
                              static_cast<double>(cone.residual), static_cast<double>(cone.gap_degrees),
                              static_cast<double>(cone.walls), static_cast<double>(card.walls)));
    std::vector<rt::EmitterTriangle> many;
    for (int i = 0; i < 5000; ++i) {
        add_quad(&many, {static_cast<double>(i % 100) * 500.0, 300.0, static_cast<double>(i / 100) * 500.0}, {8.0, 0.0, 0.0},
                 {0.0, 8.0, 0.0}, rt::EmitterKind::kSelfLit, {1.0F, 1.0F, 1.0F});
    }
    tally->check(rt::cluster_emitters(many).size() == 5000,
                 text::format("no cap on a level's lights: 5000 lamps far apart, %zu lights", rt::cluster_emitters(many).size()));
}

// (lighting round A2 - indoor ceiling lights) The emitters' shapes from their triangles: a fluorescent tube (a long
// thin strip, 8 x 1 quads of 12 x 3 units, facing down) is a line along it; a ceiling's lit panel (4 x 4 quads facing
// down, 64 units across) a panel with its normal vertical - facing up, a pool of light baked on a floor, none; a lamp head (a small box) a point. And the geometry term: a line's light
// falls as 1/d near it and 1/d^2 far off (a point of the same intensity); a panel's is a two-sided disc's.
void check_shapes(Tally* tally)
{
    constexpr std::array<float, 3> kWhite{1.0F, 1.0F, 1.0F};
    std::vector<rt::EmitterTriangle> tube;
    for (int i = 0; i < 8; ++i) {
        add_quad(&tube, {i * 12.0, 300.0, 0.0}, {12.0, 0.0, 0.0}, {0.0, 0.0, 3.0}, rt::EmitterKind::kSelfLit, kWhite);
    }
    std::vector<rt::EmitterTriangle> panel;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            add_quad(&panel, {i * 16.0, 300.0, j * 16.0}, {16.0, 0.0, 0.0}, {0.0, 0.0, 16.0}, rt::EmitterKind::kSelfLit,
                     kWhite);
        }
    }
    std::vector<rt::EmitterTriangle> head;
    for (const auto& [corner, side, other] :
         {std::array<Vec3, 3>{Vec3{0.0, 0.0, 0.0}, Vec3{8.0, 0.0, 0.0}, Vec3{0.0, 8.0, 0.0}},
          std::array<Vec3, 3>{Vec3{0.0, 0.0, 8.0}, Vec3{8.0, 0.0, 0.0}, Vec3{0.0, 8.0, 0.0}},
          std::array<Vec3, 3>{Vec3{0.0, 0.0, 0.0}, Vec3{0.0, 0.0, 8.0}, Vec3{0.0, 8.0, 0.0}},
          std::array<Vec3, 3>{Vec3{8.0, 0.0, 0.0}, Vec3{0.0, 0.0, 8.0}, Vec3{0.0, 8.0, 0.0}},
          std::array<Vec3, 3>{Vec3{0.0, 0.0, 0.0}, Vec3{8.0, 0.0, 0.0}, Vec3{0.0, 0.0, 8.0}},
          std::array<Vec3, 3>{Vec3{0.0, 8.0, 0.0}, Vec3{8.0, 0.0, 0.0}, Vec3{0.0, 0.0, 8.0}}}) {
        add_quad(&head, corner, side, other, rt::EmitterKind::kSelfLit, kWhite);
    }
    std::vector<uint32_t> owner;
    const std::vector<rt::Emitter> line = rt::cluster_emitters(tube, &owner, 1.0F);
    const bool line_ok = line.size() == 1 && line.front().shape == rt::EmitterShape::kLine &&
                         std::abs(std::abs(line.front().axis[0]) - 1.0F) < 0.01F &&
                         std::abs(line.front().half_length - 48.0F) < 8.0F &&
                         std::ranges::all_of(owner, [](uint32_t index) { return index == 0; });
    tally->check(line_ok, text::format("a tube is a line light along it (%zu lights; shape %d, axis %.2f %.2f %.2f, half "
                                       "length %.1f of 48; every triangle its)",
                                       line.size(), line.empty() ? -1 : static_cast<int>(line.front().shape),
                                       line.empty() ? 0.0 : static_cast<double>(line.front().axis[0]),
                                       line.empty() ? 0.0 : static_cast<double>(line.front().axis[1]),
                                       line.empty() ? 0.0 : static_cast<double>(line.front().axis[2]),
                                       line.empty() ? 0.0 : static_cast<double>(line.front().half_length)));
    const std::vector<rt::Emitter> flat = rt::cluster_emitters(panel, nullptr, 1.0F);
    const std::vector<rt::Emitter> pool = rt::cluster_emitters(panel, nullptr, -1.0F); // (the same, facing up)
    tally->check(flat.size() == 1 && flat.front().shape == rt::EmitterShape::kPanel && pool.empty() &&
                     std::abs(std::abs(flat.front().axis[1]) - 1.0F) < 0.01F,
                 text::format("a ceiling's lit panel is a panel light facing down (%zu lights; shape %d, normal y %.2f); "
                              "the same facing up - a pool baked on a floor - no light (%zu)",
                              flat.size(), flat.empty() ? -1 : static_cast<int>(flat.front().shape),
                              flat.empty() ? 0.0 : static_cast<double>(flat.front().axis[1]), pool.size()));
    const std::vector<rt::Emitter> point = rt::cluster_emitters(head);
    tally->check(point.size() == 1 && point.front().shape == rt::EmitterShape::kPoint,
                 text::format("a lamp head is a point light (%zu lights; shape %d)", point.size(),
                              point.empty() ? -1 : static_cast<int>(point.front().shape)));
    // the geometry: a long line near its middle and far off; a panel straight under it and to the side
    const rt::LampShape long_line{.position = {0.0F, 0.0F, 0.0F}, .shape = rt::EmitterShape::kLine,
                                  .axis = {1.0F, 0.0F, 0.0F}, .half_length = 1000.0F, .core = 2.0F, .reach = 1.0e6F};
    const auto line_at = [&](float distance) {
        return rt::lamp_geometry(long_line, {0.0F, -distance, 0.0F}, {0.0F, 1.0F, 0.0F}, nullptr);
    };
    const float near_ratio = line_at(20.0F) / line_at(40.0F); // (1/d: 2)
    const rt::LampShape short_line{.position = {0.0F, 0.0F, 0.0F}, .shape = rt::EmitterShape::kLine,
                                   .axis = {1.0F, 0.0F, 0.0F}, .half_length = 10.0F, .core = 2.0F, .reach = 1.0e6F};
    const auto short_at = [&](float distance) {
        return rt::lamp_geometry(short_line, {0.0F, -distance, 0.0F}, {0.0F, 1.0F, 0.0F}, nullptr);
    };
    const float far_ratio = short_at(2000.0F) / short_at(4000.0F); // (1/d^2: 4)
    const rt::LampShape disc{.position = {0.0F, 0.0F, 0.0F}, .shape = rt::EmitterShape::kPanel,
                             .axis = {0.0F, -1.0F, 0.0F}, .core = 10.0F, .reach = 1.0e6F};
    const float below = rt::lamp_geometry(disc, {0.0F, -10.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, nullptr); // (1/2: r = d)
    const float level = rt::lamp_geometry(disc, {30.0F, 0.0F, 0.0F}, {-1.0F, 0.0F, 0.0F}, nullptr); // (edge-on: 0)
    tally->check(std::abs(near_ratio - 2.0F) < 0.05F && std::abs(far_ratio - 4.0F) < 0.05F &&
                     std::abs(below - 0.5F) < 0.01F && level < 1e-4F,
                 text::format("the lamps' geometry: a line's light 1/d near it (x%.3f at half the distance) and 1/d^2 far "
                              "(x%.3f); a panel's on its axis at its radius %.3f (a disc's 0.5), edge-on %.4f",
                              static_cast<double>(near_ratio), static_cast<double>(far_ratio),
                              static_cast<double>(below), static_cast<double>(level)));
}

void check_sources(Tally* tally)
{
    text::print("the light sources (on the processor):\n");
    constexpr std::array<float, 3> kOrange{1.0F, 0.6F, 0.2F};
    // a lamp head of 4 x 4 small quads standing up (a vertical sign, 32 x 32 units), and another 600 units away
    std::vector<rt::EmitterTriangle> triangles;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            add_quad(&triangles, {(i * 8.0) - 16.0, 200.0 + (j * 8.0), 0.0}, {8.0, 0.0, 0.0}, {0.0, 8.0, 0.0},
                     rt::EmitterKind::kGlow, kOrange);
        }
    }
    add_quad(&triangles, {600.0, 200.0, 0.0}, {16.0, 0.0, 0.0}, {0.0, 16.0, 0.0}, rt::EmitterKind::kGlow, kOrange);
    std::vector<rt::Emitter> found = rt::cluster_emitters(triangles);
    tally->check(found.size() == 2, text::format("two lamps apart are two lights (%zu)", found.size()));
    if (found.size() == 2) {
        const rt::Emitter& big = found.front();
        tally->check(std::abs(big.position[0]) < 0.01F && std::abs(big.position[1] - 216.0F) < 0.01F &&
                         std::abs(big.position[2]) < 0.01F,
                     text::format("the sign of 32 triangles is one light at its centre (%.2f %.2f %.2f), the bigger "
                                  "first",
                                  static_cast<double>(big.position[0]), static_cast<double>(big.position[1]),
                                  static_cast<double>(big.position[2])));
        tally->check(std::abs(big.colour[0] - 1.0F) < 1e-5F && std::abs(big.colour[1] - 0.6F) < 1e-5F &&
                         std::abs(big.intensity - 1.0F) < 1e-4F && big.material == 7,
                     text::format("its colour the triangles' (brightest 1), intensity %.3f (its brightness), its "
                                  "material",
                                  static_cast<double>(big.intensity)));
        const float size = std::hypot(32.0F, 32.0F) * 0.5F;
        const float core = std::sqrt(32.0F * 32.0F / 3.14159265F); // (a disc of its area)
        tally->check(std::abs(big.size - size) < 1e-3F && std::abs(big.core - core) < 1e-3F &&
                         std::abs(big.reach - std::clamp(core * rt::kEmitterReachPerCore, rt::kEmitterMinReach,
                                                         rt::kEmitterMaxReach)) < 1e-3F,
                     text::format("its size %.2f (half its diagonal), core %.2f (a disc of its area) and reach %.1f",
                                  static_cast<double>(big.size), static_cast<double>(big.core),
                                  static_cast<double>(big.reach)));
    }
    // (round LAMPS4) the clusters don't depend on the triangles' order: three heads 0.6 join apart in a row - given the
    // middle one first it seeded one cluster of all three, given in a row two (the world's meshes come in the frame's draw
    // order: the same bake found 214 or 215 candidates)
    {
        constexpr double kStep = 0.6 * static_cast<double>(rt::kEmitterJoin);
        std::vector<rt::EmitterTriangle> row;
        for (const double x : {0.0, kStep, 2.0 * kStep}) {
            add_quad(&row, {x, 300.0, 0.0}, {4.0, 0.0, 0.0}, {0.0, 4.0, 0.0}, rt::EmitterKind::kTextured, kOrange);
        }
        std::vector<rt::EmitterTriangle> middle_first{row.at(2), row.at(3), row.at(0), row.at(1), row.at(4), row.at(5)};
        std::vector<uint32_t> owner_row;
        std::vector<uint32_t> owner_middle;
        const std::vector<rt::Emitter> in_row = rt::cluster_emitters(row, &owner_row);
        const std::vector<rt::Emitter> in_middle = rt::cluster_emitters(middle_first, &owner_middle);
        const bool same = in_row.size() == in_middle.size() &&
                          std::ranges::equal(in_row, in_middle, [](const rt::Emitter& a, const rt::Emitter& b) {
                              return a.position == b.position && a.intensity == b.intensity;
                          }) &&
                          owner_row.at(0) == owner_middle.at(2) && owner_row.at(2) == owner_middle.at(0) &&
                          owner_row.at(4) == owner_middle.at(4);
        tally->check(same, text::format("the same triangles in another order make the same lights (%zu and %zu)",
                                        in_row.size(), in_middle.size()));
    }
    // a pool of light on the ground (flat, facing up): a glow is lifted by its core; a self-lit one is left out
    std::vector<rt::EmitterTriangle> pool;
    add_quad(&pool, {-40.0, 0.0, -40.0}, {80.0, 0.0, 0.0}, {0.0, 0.0, 80.0}, rt::EmitterKind::kGlow, kOrange);
    found = rt::cluster_emitters(pool);
    tally->check(found.size() == 1 && std::abs(found.front().position[1] - found.front().core) < 1e-3F &&
                     std::abs(found.front().core - rt::emitter_core(80.0F * 80.0F)) < 1e-3F,
                 "a glow's pool on the ground is a light lifted by its core (a disc of its area)");
    // (added for the washed-out streets) a big glow on the ground - as New Orleans' streets draw them, 200 units across -
    // lights a pool, not the street: an eighth of the light under it or less 600 units away (it was a third)
    std::vector<rt::EmitterTriangle> street;
    add_quad(&street, {-100.0, 0.0, -100.0}, {200.0, 0.0, 0.0}, {0.0, 0.0, 200.0}, rt::EmitterKind::kGlow,
             {1.0F, 1.0F, 1.0F});
    found = rt::cluster_emitters(street);
    if (found.size() == 1) {
        const rt::Emitter& glow = found.front();
        const float below = rt::light_falloff(glow.position[1], glow.core, glow.reach);
        const float away = rt::light_falloff(std::hypot(600.0F, glow.position[1]), glow.core, glow.reach);
        tally->check(away <= 0.125F * below && glow.reach <= rt::kEmitterMaxReach,
                     text::format("a street-wide glow: %.3f of its light under it, %.4f 600 units away (reach %.0f)",
                                  static_cast<double>(below), static_cast<double>(away),
                                  static_cast<double>(glow.reach)));
    } else {
        tally->check(false, text::format("a street-wide glow is one light (%zu)", found.size()));
    }
    for (rt::EmitterTriangle& triangle : pool) {
        triangle.kind = rt::EmitterKind::kSelfLit;
    }
    tally->check(rt::cluster_emitters(pool).empty(), "a self-lit pool on the ground is no light");
    // the self-lit candidates (round A3: in any level - the bake confirms them), the falloff
    tally->check(rt::self_lit_triangle(120.0F, 40.0F) && !rt::self_lit_triangle(120.0F, 90.0F) &&
                     !rt::self_lit_triangle(90.0F, 30.0F) && rt::candidate_kind(rt::EmitterKind::kSelfLit) &&
                     rt::candidate_kind(rt::EmitterKind::kTextured) && !rt::candidate_kind(rt::EmitterKind::kGlow),
                 "self-lit candidates: far brighter than the level's median, a candidate the bake must confirm");
    // (round A3) the original's light cards: an additive still mesh (hidden in the relit level, a glow's evidence for the
    // bake); not a blended one (the bake's shadows' rule), not water or a moving effect, not an opaque surface
    tally->check(rt::light_card(1, false) && rt::light_card(2, false) && !rt::light_card(1, true) &&
                     !rt::light_card(0, false) && !rt::light_card(5, false),
                 "a light card: drawn additively, its texture still - not opaque, blended or moving");
    // (round A3) a lamp drawn in a texture: near white or a lamp's colour, far over its texture's median
    tally->check(rt::lamp_texel({0.9F, 0.9F, 0.85F}, 0.1F) && rt::lamp_texel({1.0F, 0.7F, 0.3F}, 0.1F) &&
                     !rt::lamp_texel({0.9F, 0.9F, 0.85F}, 0.6F) && !rt::lamp_texel({1.0F, 0.1F, 0.1F}, 0.05F) &&
                     !rt::lamp_texel({0.3F, 0.9F, 0.2F}, 0.05F) && !rt::lamp_texel({0.5F, 0.5F, 0.5F}, 0.05F),
                 "a lamp texel: bright, a white or a blackbody's colour, far over its texture (not white paint, a red "
                 "sign, green, grey)");
    {
        // (round FG - one lamp-texel test) the light store's code tells the shading the bake's own test: over a grid of
        // texels and medians the coded test refuses nothing the bake's takes, and takes over it only within the floor's
        // step (1/126 of the luminance); a pale facade's mortar and stone (bright, warm, its texture's median high) emit
        // nothing - the old shading's "brightest channel over 0.6 - 0.7" lit them at the lamp's luminance; a blended
        // surface's lamp texels only where drawn solid; code 0 - the whole surface
        std::size_t refused = 0;
        std::size_t over = 0;
        std::size_t tried = 0;
        constexpr int kSteps = 12;
        for (int m = 0; m <= kSteps; ++m) {
            const float median = 0.4F * static_cast<float>(m) / kSteps;
            const uint8_t code = rt::lamp_texel_code(rt::kTexelOverTexture * median, false);
            for (int r = 0; r <= kSteps; ++r) {
                for (int g = 0; g <= kSteps; ++g) {
                    for (int b = 0; b <= kSteps; ++b) {
                        const std::array<float, 3> linear{static_cast<float>(r) / kSteps, static_cast<float>(g) / kSteps,
                                                          static_cast<float>(b) / kSteps};
                        const bool bake = rt::lamp_texel(linear, median);
                        const bool shown = rt::lamp_texel_coded(linear, 1.0F, code);
                        ++tried;
                        refused += bake && !shown ? 1 : 0;
                        if (shown && !bake) {
                            const float luma = (0.2126F * linear[0]) + (0.7152F * linear[1]) + (0.0722F * linear[2]);
                            over += luma < rt::kTexelOverTexture * median - (1.0F / 126.0F) ? 1 : 0;
                        }
                    }
                }
            }
        }
        const uint8_t facade = rt::lamp_texel_code(rt::kTexelOverTexture * 0.35F, false);
        const uint8_t blended = rt::lamp_texel_code(0.0F, true);
        tally->check(refused == 0 && over == 0 && !rt::lamp_texel_coded({0.75F, 0.7F, 0.6F}, 1.0F, facade) &&
                         !rt::lamp_texel_coded({0.9F, 0.8F, 0.7F}, 1.0F, facade) &&
                         rt::lamp_texel_coded({1.0F, 0.95F, 0.9F}, 1.0F, facade) &&
                         rt::lamp_texel_coded({0.9F, 0.9F, 0.9F}, 0.75F, blended) &&
                         !rt::lamp_texel_coded({0.9F, 0.9F, 0.9F}, 0.2F, blended) &&
                         rt::lamp_texel_coded({0.1F, 0.1F, 0.1F}, 0.0F, 0U),
                     text::format("the shading's lamp texels are the bake's: %zu texels x medians, %zu the bake takes refused, "
                                  "%zu taken beyond the floor's step; a pale facade's stone and mortar dark, its lamp's "
                                  "white lit; a blended lamp's solid texels alone",
                                  tried, refused, over));
    }
    {
        // (round SUBPIX - one emission map) a panel of lamp dots - one lamp texel in 64 on a dark texture: its emission
        // map's every level holds level 0's mean (the flux kept at any distance), the 8 x 8 level a dot's whole emission
        // spread over each texel; the old rule - the lamp-texel test on the texel filtered to that level - emitted nothing
        // there. A blended surface's map: only the solid dots.
        constexpr uint32_t kSide = 64;
        constexpr uint32_t kEvery = 8;
        render::texel::Image panel;
        panel.width = kSide;
        panel.height = kSide;
        for (uint32_t y = 0; y < kSide; ++y) {
            for (uint32_t x = 0; x < kSide; ++x) {
                const bool dot = x % kEvery == 3 && y % kEvery == 5;
                const auto alpha = static_cast<uint8_t>(dot && x % (2 * kEvery) == 3 ? 255 : (dot ? 40 : 255));
                panel.texels.push_back(dot ? std::array<uint8_t, 4>{255, 250, 240, alpha} : std::array<uint8_t, 4>{40, 40, 40, 255});
            }
        }
        const float median = static_cast<float>(rt::linear_from_display(40.0 / 255.0));
        const uint8_t code = rt::lamp_texel_code(rt::kTexelOverTexture * median, false);
        const std::vector<rt::EmissionLevel> map = rt::emission_map(panel, code);
        const std::array<float, 3> mean = rt::emission_mean(map.front());
        double worst = 0.0;
        for (const rt::EmissionLevel& level : map) {
            const std::array<float, 3> at = rt::emission_mean(level);
            for (std::size_t k = 0; k < 3; ++k) {
                worst = std::max(worst, std::abs(static_cast<double>(at[k]) / static_cast<double>(mean[k]) - 1.0));
            }
        }
        const rt::EmissionLevel& eight = core::at(map, 3);
        double spread = 0.0;
        for (const std::array<float, 3>& texel : eight.texels) {
            spread = std::max(spread, std::abs(static_cast<double>(texel[1]) / static_cast<double>(mean[1]) - 1.0));
        }
        // the old rule at that level: the texels' display-referred mean (a mip of the game's texture) tested
        const float filtered = (63.0F * (40.0F / 255.0F) + (250.0F / 255.0F)) / 64.0F;
        const float lin = static_cast<float>(rt::linear_from_display(static_cast<double>(filtered)));
        const bool old_lit = rt::lamp_texel_coded({lin, lin, lin}, 1.0F, code);
        const std::array<float, 3> solid =
            rt::emission_mean(rt::emission_map(panel, rt::lamp_texel_code(rt::kTexelOverTexture * median, true)).front());
        const float dot_green = static_cast<float>(rt::linear_from_display(250.0 / 255.0));
        tally->check(map.size() == 7 && eight.width == kSide / kEvery && worst < 1e-5 && spread < 1e-5 && !old_lit &&
                         std::abs((mean[1] * static_cast<float>(kEvery * kEvery)) - dot_green) < 1e-4F &&
                         std::abs((solid[1] / mean[1]) - 0.5F) < 1e-4F,
                     text::format("an emission map keeps its flux at every level: %zu levels, each one's mean within %.2g of "
                                  "level 0's (%.5f), the 8 x 8 level's texels within %.2g of it - the old rule (the test on "
                                  "the filtered texel) there: %s; a blended surface's map %.3f of it (its solid dots)",
                                  map.size(), worst, static_cast<double>(mean[1]), spread, old_lit ? "lit" : "nothing",
                                  static_cast<double>(solid[1] / mean[1])));
        // (round SUBPIX) the split of a small emitter's directly seen light between the splat and the draws: whole at
        // most two pixels, none from eight, log-linear between (half at four), never above 1 or below 0
        // (round LAMPAREA) the map's mean over a triangle of texture coordinates, against a dense grid of points: a few
        // texels, many repeats, a narrow one, mirrored and negative ones, and one whose coordinates lie on a line
        {
            rt::EmissionLevel stripes{.width = 32, .height = 16, .texels = {}};
            for (uint32_t y = 0; y < stripes.height; ++y) {
                for (uint32_t x = 0; x < stripes.width; ++x) {
                    const bool tube = x >= 3 && x < 7 && y >= 2 && y < 13;
                    stripes.texels.push_back(tube ? std::array<float, 3>{1.0F, 0.5F, 0.25F} : std::array<float, 3>{});
                }
            }
            const rt::EmissionArea area(stripes);
            using Uvs = std::array<std::array<float, 2>, 3>;
            const std::array<Uvs, 7> cases{Uvs{{{0.0F, 0.0F}, {1.0F, 0.0F}, {0.0F, 1.0F}}},
                                           Uvs{{{0.05F, 0.1F}, {0.3F, 0.2F}, {0.15F, 0.9F}}},
                                           Uvs{{{0.0F, 0.0F}, {8.0F, 0.0F}, {8.0F, 2.0F}}},
                                           Uvs{{{-3.3F, 2.2F}, {5.1F, -1.4F}, {0.4F, 3.7F}}},
                                           Uvs{{{0.11F, 0.0F}, {0.12F, 6.0F}, {0.16F, 6.0F}}},
                                           Uvs{{{1.0F, 0.0F}, {0.0F, 0.0F}, {1.0F, -1.0F}}},
                                           Uvs{{{0.0F, 0.5F}, {1.0F, 0.5F}, {0.5F, 0.5F}}}};
            bool close = true;
            for (const Uvs& uvs : cases) {
                constexpr uint32_t kGrid = 1500;
                double sum = 0.0;
                for (uint32_t i = 0; i < kGrid; ++i) {
                    for (uint32_t j = 0; i + j < kGrid; ++j) {
                        const double b = (i + (1.0 / 3.0)) / kGrid;
                        const double c = (j + (1.0 / 3.0)) / kGrid;
                        const double u = ((1.0 - b - c) * uvs[0][0]) + (b * uvs[1][0]) + (c * uvs[2][0]);
                        const double v = ((1.0 - b - c) * uvs[0][1]) + (b * uvs[1][1]) + (c * uvs[2][1]);
                        const auto x = static_cast<uint32_t>((u - std::floor(u)) * stripes.width) % stripes.width;
                        const auto y = static_cast<uint32_t>((v - std::floor(v)) * stripes.height) % stripes.height;
                        sum += static_cast<double>(core::at(stripes.texels, (std::size_t{y} * stripes.width) + x)[0]);
                    }
                }
                const double points = sum / (0.5 * kGrid * (kGrid + 1.0));
                const std::array<float, 3> got = area.mean_over(uvs);
                const bool same = std::fabs(static_cast<double>(got[0]) - points) <= 0.002 + (0.01 * points) &&
                                  std::fabs(got[1] - (0.5F * got[0])) < 1e-5F;
                if (!same) {
                    std::printf("  emission area: %.5f, points %.5f\n", static_cast<double>(got[0]), points);
                }
                close = close && same;
            }
            tally->check(close, "an emission map's mean over a triangle is its exact area's (repeats, narrow, mirrored, a line)");
        }
        tally->check(rt::emission_splat_share(0.01F) == 1.0F && rt::emission_splat_share(rt::kSplatWholeAtMost) == 1.0F &&
                         std::abs(rt::emission_splat_share(4.0F) - 0.5F) < 1e-6F &&
                         rt::emission_splat_share(rt::kSplatNoneAtLeast) == 0.0F && rt::emission_splat_share(1e6F) == 0.0F,
                     "a small emitter's splatted share: whole up to 2 drawn pixels, half at 4, none from 8");
    }
    const float reach = 400.0F;
    const float core = rt::point_core(reach);
    tally->check(std::abs(rt::light_falloff(0.0F, core, reach) - 1.0F) < 1e-6F &&
                     rt::light_falloff(reach, core, reach) == 0.0F &&
                     std::abs(rt::light_falloff(core, core, reach) -
                              (0.5F * std::pow(1.0F - std::pow(rt::kPointCoreShare, 4.0F), 2.0F))) < 1e-5F &&
                     rt::light_falloff(10.0F * core, core, reach) < 0.01F,
                 "the falloff: 1 at the light, about 1/2 at its core's edge, under 1% ten cores away, 0 at its reach");
    // (lighting round A3 - each lamp by its own daylight, no "dark level": rt_lights.h lamp_on - one rule for the pass
    // and relit's per-vertex lamps) a street lamp whose light equals noon's sky x its surfaces' K at a sky of 0.02:
    // off at noon's 1, on at night's 0.001, half on at its switch; indoors (no sky) always; unknown: the open sky's rule
    {
        const float street_switch = 0.02F;
        const float noon = rt::lamp_on(street_switch, 1.0F, 0.0F);
        const float night = rt::lamp_on(street_switch, 0.001F, 0.0F);
        const float dusk = rt::lamp_on(street_switch, street_switch, 0.0F);
        const float indoors = rt::lamp_on(rt::kLampAlwaysOn, 1.0F, 0.0F);
        tally->check(noon == 0.0F && night == 1.0F && std::abs(dusk - 0.5F) < 1e-4F && indoors == 1.0F &&
                         rt::lamp_on(0.0F, 1.0F, 0.25F) == 0.25F &&
                         rt::lamp_sky_now({.on = true, .sky_light = {1.0F, 1.0F, 1.0F}}) > 0.99F &&
                         rt::open_sky_lamps({.on = true, .lamps = 0.25F}) == 0.25F,
                     text::format("a lamp by its own daylight: a street lamp %.2f at noon, %.2f at night, %.2f at its "
                                  "switch; indoors %.2f at noon; unknown - the open sky's rule",
                                  static_cast<double>(noon), static_cast<double>(night), static_cast<double>(dusk),
                                  static_cast<double>(indoors)));
        // (the night colour round) the published state is pre-exposed: its sky's light over the pre-exposure is the
        // global unit's the switches are in - a night's sky, 65536 x in the state, still switches a street lamp on
        const float night_sky = 1.5e-6F;
        const float pre = 65536.0F;
        const float read = rt::lamp_sky_now(
            {.on = true, .sky_light = {night_sky * pre, night_sky * pre, night_sky * pre}, .pre_exposure = pre});
        tally->check(std::abs(read - night_sky) < 1e-9F && rt::lamp_on(street_switch, read, 0.0F) == 1.0F,
                     text::format("the lamps' sky now in the global unit, the pre-exposure divided out: %.3g (the "
                                  "state's %.3g), a street lamp on",
                                  static_cast<double>(read), static_cast<double>(night_sky * pre)));
    }
    // the view's selection: a camera at the origin looking down -z (D3D's right-handed look-at, as the game's)
    std::array<float, 16> view_matrix{};
    std::array<float, 16> projection{};
    constexpr std::array<float, 3> kOrigin{0.0F, 0.0F, 0.0F};
    constexpr std::array<float, 3> kAhead{0.0F, 0.0F, -1.0F};
    constexpr std::array<float, 3> kUpward{0.0F, 1.0F, 0.0F};
    maths::matrix_look_at_rh(view_matrix, kOrigin, kAhead, kUpward);
    maths::matrix_perspective_rh(projection, 2.0F, 1.5F, 1.0F, 5000.0F);
    rt::ViewLightRequest request;
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            float sum = 0.0F;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += core::at(view_matrix, (row * 4) + k) * core::at(projection, (k * 4) + column);
            }
            core::at(core::at(request.view_projection, row), column) = sum;
        }
    }
    tally->check(rt::sphere_in_frustum(request.view_projection, {0.0F, 0.0F, -100.0F}, 1.0F) &&
                     !rt::sphere_in_frustum(request.view_projection, {0.0F, 0.0F, 3000.0F}, 400.0F) &&
                     rt::sphere_in_frustum(request.view_projection, {0.0F, 0.0F, 300.0F}, 400.0F),
                 "the frustum: ahead in, far behind out, a reach over the camera in");
    // (round LAMPS6 - no lamp, no light) the frame record's point lights (the game's light nodes) are no lamps: only the
    // level's emitters are a view's lights
    rt::FrameRecord record;
    record.lights.push_back({.kind = rt::Light::Kind::kPoint, .colour = {0.5F, 0.5F, 0.25F},
                             .position = {0.0F, 0.0F, -300.0F}, .radius = 400.0F});
    rt::LevelEmitters level;
    level.emitters.push_back({.position = {0.0F, 0.0F, -2000.0F}, .size = 10.0F, .colour = {1.0F, 1.0F, 1.0F},
                              .intensity = 1.0F, .reach = 500.0F, .material = 0, .kind = rt::EmitterKind::kGlow});
    level.emitters.push_back(point_lamp(record.lights.front()));
    level.emitters.push_back(point_lamp({.kind = rt::Light::Kind::kPoint, .colour = {1.0F, 1.0F, 1.0F},
                                         .position = {0.0F, 0.0F, 3000.0F}, .radius = 400.0F})); // (behind: out)
    request.camera = {0.0F, 0.0F, 0.0F};
    request.max = 8;
    std::vector<rt::Emitter> lights = rt::select_view_lights(record, &level, request);
    tally->check(lights.size() == 2 && lights.front().kind == rt::EmitterKind::kPoint &&
                     std::abs(lights.front().intensity - 0.5F) < 1e-6F &&
                     std::abs(lights.front().colour[2] - 0.5F) < 1e-6F,
                 text::format("the view's lights: the one behind left out, the near lamp first (%zu)", lights.size()));
    request.max = 1;
    lights = rt::select_view_lights(record, &level, request);
    request.max = 8;
    request.emitters = false;
    const std::vector<rt::Emitter> none = rt::select_view_lights(record, &level, request);
    tally->check(lights.size() == 1 && none.empty(),
                 "rt_lights_max caps them; with the emitters left out the record's point light lights nothing");
    // (round SL) the game's own lights switched by the game: a night light the level's scripts turned on shines at the
    // brightness the game gives it whatever the photocell says (noon here), one it never turns on stays dark
    {
        constexpr uint32_t kOn = 0x51U;
        constexpr uint32_t kHalfOn = 0x52U;
        constexpr uint32_t kNeverOn = 0x53U;
        rt::FrameRecord game;
        game.game_lights.push_back({.owner = kOn, .strength = 1.0F});
        game.game_lights.push_back({.owner = kHalfOn, .strength = 0.5F});
        game.game_lights.push_back({.owner = kNeverOn, .strength = 0.0F});
        rt::LevelEmitters street;
        for (const uint32_t owner : {kOn, kHalfOn, kNeverOn}) {
            street.emitters.push_back({.position = {static_cast<float>(owner) - 82.0F, 0.0F, -300.0F},
                                       .size = 4.0F,
                                       .colour = {1.0F, 0.6F, 0.2F},
                                       .intensity = 2.0F,
                                       .reach = 400.0F,
                                       .kind = rt::EmitterKind::kPoint,
                                       .switch_sky = 0.01F, // (a photocell's: off under noon's sky)
                                       .game_light = owner});
        }
        rt::ViewLightRequest noon = request;
        noon.max = 8;
        noon.emitters = true;
        noon.sky_now = 1.0F; // (far over the photocell's switch)
        noon.open_lamps = 0.0F;
        const std::vector<rt::Emitter> shining = rt::select_view_lights(game, &street, noon);
        float on = 0.0F;
        float half = 0.0F;
        bool never = false;
        for (const rt::Emitter& lamp : shining) {
            on = lamp.game_light == kOn ? lamp.intensity : on;
            half = lamp.game_light == kHalfOn ? lamp.intensity : half;
            never = never || lamp.game_light == kNeverOn;
        }
        tally->check(shining.size() == 2 && on == 2.0F && half == 1.0F && !never &&
                         rt::lamp_on(0.01F, 1.0F, 0.0F) < 0.01F,
                     text::format("the game's lights by the game's switch (%zu shining: on %.2f, half %.2f) - the "
                                  "photocell would have them off; one the game never turns on stays dark",
                                  shining.size(), static_cast<double>(on), static_cast<double>(half)));
    }
}

// --- the scene ---------------------------------------------------------------------------------------------------

// A box (or, with no height, the floor square): its albedo (the material's colour), the colour it's drawn with.
struct Solid {
    Vec3 low{};
    Vec3 high{};
    Rgb albedo{};
    uint32_t drawn = 0;
};

constexpr double kFloorHalf = 150.0;
const std::array<Solid, 2> kScene{{
    {.low = {-kFloorHalf, 0.0, -kFloorHalf},
     .high = {kFloorHalf, 0.0, kFloorHalf},
     .albedo = {0.8, 0.8, 0.8},
     .drawn = 0xFF202020},
    {.low = {-10.0, 0.0, -20.0}, .high = {10.0, 30.0, 20.0}, .albedo = {0.5, 0.6, 0.7}, .drawn = 0xFF282C30},
}};

constexpr Vec3 kEye{0.0, 140.0, 190.0};
constexpr Vec3 kAt{0.0, 0.0, 0.0};
constexpr Vec3 kUp{0.0, 1.0, 0.0};

struct Hit {
    double distance = kNoHit;
    Vec3 normal{};
};
Hit intersect(const Solid& solid, const Vec3& origin, const Vec3& direction)
{
    constexpr double kParallel = 1e-12;
    double enter = 0.0;
    double leave = kNoHit;
    Vec3 normal{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double from = core::at(origin, axis);
        const double along = core::at(direction, axis);
        const double low = core::at(solid.low, axis);
        const double high = core::at(solid.high, axis);
        if (std::abs(along) < kParallel) {
            if (from < low || from > high) {
                return {};
            }
            continue;
        }
        const bool rising = along > 0.0;
        const double near_t = ((rising ? low : high) - from) / along;
        const double far_t = ((rising ? high : low) - from) / along;
        if (near_t > enter) {
            enter = near_t;
            normal = {};
            core::at(normal, axis) = rising ? -1.0 : 1.0;
        }
        leave = std::min(leave, far_t);
        if (enter > leave) {
            return {};
        }
    }
    if (enter <= 0.0) {
        return {};
    }
    return {.distance = enter, .normal = normal};
}

struct View {
    Vec3 eye{};
    Vec3 right{};
    Vec3 up{};
    Vec3 back{};
    double half_width = 0.0;
    double half_height = 0.0;
};
View view_from(const Vec3& eye)
{
    View view;
    view.eye = eye;
    view.back = normalised(minus(eye, kAt));
    view.right = normalised(cross(kUp, view.back));
    view.up = cross(view.back, view.right);
    view.half_width = kHalfFovTan;
    view.half_height = kHalfFovTan * static_cast<double>(kTargetHeight) / static_cast<double>(kTargetWidth);
    return view;
}

struct Seen {
    std::size_t solid = kNoSurface;
    Vec3 normal{};
    Vec3 point{};
    double distance = 0.0;
};
Seen seen_at(const View& view, double px, double py)
{
    const double ndc_x = (2.0 * px / kTargetWidth) - 1.0;
    const double ndc_y = 1.0 - (2.0 * py / kTargetHeight);
    const Vec3 direction = normalised(
        step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height), view.back, -1.0));
    Seen seen;
    double nearest = kNoHit;
    for (std::size_t index = 0; index < kScene.size(); ++index) {
        const Hit hit = intersect(core::at(kScene, index), view.eye, direction);
        if (hit.distance < nearest) {
            nearest = hit.distance;
            seen = {.solid = index + 1, .normal = hit.normal, .point = step(view.eye, direction, hit.distance),
                    .distance = hit.distance};
        }
    }
    return seen;
}

// A lamp as the reference lights with it (its colour x intensity x its texture's tint).
struct Lamp {
    Vec3 position{};
    double size = 0.0;
    Rgb light{};
    double reach = 0.0;
    double core = 0.0; // (its falloff's: rt::Emitter::core)
};

// A point light's lamp (its core rt::point_core's).
Lamp point_lamp(const Vec3& at, const Rgb& light, double reach)
{
    return {.position = at, .size = 0.0, .light = light, .reach = reach,
            .core = static_cast<double>(rt::kPointCoreShare) * reach};
}

double falloff(double d, double core, double reach)
{
    if (!(d < reach) || !(core > 0.0)) {
        return 0.0;
    }
    const double x = d / reach;
    const double window = 1.0 - (x * x * x * x);
    return window * window * core * core / ((core * core) + (d * d));
}

// (added for the cut-outs) The share of the lamps' light the box lets through in the reference: 0 solid, 1 while its
// material is cut out everywhere (its texels' alpha under the test's reference - the rays go through it); (round PT-B)
// between for a seen-through box (its coverage's complement).
double& box_through()
{
    static double through = 0.0;
    return through;
}

// The share of the lamp's light that reaches the surface (0: blocked).
double lamp_seen(const Seen& seen, const Lamp& lamp)
{
    const double offset = kOffsetScale * (1.0 + (seen.distance * 0.0005) + (seen.distance * seen.distance * 6e-8));
    const Vec3 origin = step(seen.point, seen.normal, offset);
    const Vec3 to = minus(lamp.position, origin);
    const double dist = length_of(to);
    const double stop = dist - lamp.size;
    if (stop <= 0.0) {
        return 1.0;
    }
    const Vec3 direction = normalised(to);
    double through = 1.0;
    for (std::size_t i = 0; i < kScene.size(); ++i) {
        const Hit hit = intersect(core::at(kScene, i), origin, direction);
        if (hit.distance <= stop) {
            // (a ray that meets the box crosses two of its sides, each letting its share through)
            through *= i == 1 ? box_through() * box_through() : 0.0;
        }
    }
    return through;
}

struct Answer {
    Rgb added{};                 // strength x albedo x light
    double raw = 0.0;            // the light's luminance before it was held under the knee
    std::vector<bool> blocked{}; // each lamp's shadow ray
    bool close = false;          // the last lamp traced and the first not nearly as bright: either may be picked
};
// The pass's answer at a surface: every lamp's light, the brightest `traced` traced, the rest in the traced ones' share.
Answer answer_at(const Seen& seen, std::span<const Lamp> lamps, unsigned traced)
{
    Answer answer;
    struct Each {
        Rgb light{};
        double weight = 0.0;
        bool blocked = false;
        double seen = 1.0; // (round PT-B: the share that gets through)
    };
    std::vector<Each> each;
    for (const Lamp& lamp : lamps) {
        const Vec3 to = minus(lamp.position, seen.point);
        const double dist = length_of(to);
        const double facing = dot(seen.normal, normalised(to));
        Each item;
        item.seen = lamp_seen(seen, lamp);
        item.blocked = item.seen < 1.0;
        answer.blocked.push_back(item.blocked);
        if (dist < lamp.reach && facing > 0.0) {
            const double scale = falloff(dist, lamp.core, lamp.reach) * facing;
            item.light = {core::at(lamp.light, 0) * scale, core::at(lamp.light, 1) * scale, core::at(lamp.light, 2) * scale};
            item.weight = (0.299 * item.light[0]) + (0.587 * item.light[1]) + (0.114 * item.light[2]);
        }
        each.push_back(item);
    }
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < each.size(); ++i) {
        if (core::at(each, i).weight > 0.0) {
            order.push_back(i);
        }
    }
    std::ranges::stable_sort(order, [&](std::size_t one, std::size_t other) {
        return core::at(each, one).weight > core::at(each, other).weight;
    });
    constexpr double kClose = 0.02;
    if (order.size() > traced && traced > 0) {
        const double last = core::at(each, core::at(order, traced - 1)).weight;
        const double next = core::at(each, core::at(order, traced)).weight;
        answer.close = last - next <= kClose * last;
    }
    Rgb lit{};
    Rgb rest{};
    double through = 0.0;
    double total = 0.0;
    for (std::size_t k = 0; k < order.size(); ++k) {
        const Each& item = core::at(each, core::at(order, k));
        if (k < traced) {
            const double seen_share = item.seen;
            for (std::size_t c = 0; c < 3; ++c) {
                core::at(lit, c) += core::at(item.light, c) * seen_share;
            }
            through += seen_share * item.weight;
            total += item.weight;
        } else {
            for (std::size_t c = 0; c < 3; ++c) {
                core::at(rest, c) += core::at(item.light, c);
            }
        }
    }
    const Rgb& albedo = core::at(kScene, seen.solid - 1).albedo;
    const double share = total > 0.0 ? through / total : 0.0;
    Rgb light{};
    for (std::size_t c = 0; c < 3; ++c) {
        core::at(light, c) = core::at(lit, c) + (core::at(rest, c) * share);
    }
    // (lighting round A: the sum as it is - no knee)
    answer.raw = (0.299 * light[0]) + (0.587 * light[1]) + (0.114 * light[2]);
    for (std::size_t c = 0; c < 3; ++c) {
        // (round F: the albedo - the material's display-referred colour - decoded to linear light, as the pass does)
        core::at(answer.added, c) =
            static_cast<double>(kStrength) * render::rt::linear_from_display(core::at(albedo, c)) * core::at(light, c);
    }
    return answer;
}

// --- the meshes and materials through the backend -------------------------------------------------------------------

std::vector<std::array<float, 3>> triangles_of(const Solid& solid)
{
    using Corner = std::array<int, 3>;
    const auto corner = [&solid](const Corner& at) {
        std::array<float, 3> out{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            core::at(out, axis) =
                static_cast<float>(core::at(at, axis) != 0 ? core::at(solid.high, axis) : core::at(solid.low, axis));
        }
        return out;
    };
    std::vector<std::array<float, 3>> out;
    const auto quad = [&](const std::array<Corner, 4>& corners) {
        for (const std::size_t index : {0U, 1U, 2U, 0U, 2U, 3U}) {
            out.push_back(corner(core::at(corners, index)));
        }
    };
    quad({{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}});
    if (y_of(solid.high) == y_of(solid.low)) {
        return out;
    }
    quad({{{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}}});
    quad({{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}});
    quad({{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}});
    quad({{{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}}});
    quad({{{1, 0, 0}, {1, 0, 1}, {1, 1, 1}, {1, 1, 0}}});
    return out;
}

struct SceneMesh {
    rt::MeshId id = 0;
    rt::MaterialId material = 0;
    render::GpuVertexBuffer* vertices = nullptr;
    std::vector<std::array<float, 3>> triangles;
    uint32_t drawn = 0;
    uint32_t flags = kWorldOpaque; // (added for the cut-outs) the instance's flags
};

void put_float(std::span<uint8_t> bytes, std::size_t at, float value)
{
    std::memcpy(bytes.subspan(at, sizeof(value)).data(), &value, sizeof(value));
}
void put_word(std::span<uint8_t> bytes, std::size_t at, uint32_t value)
{
    std::memcpy(bytes.subspan(at, sizeof(value)).data(), &value, sizeof(value));
}

bool make_solid(render::Gpu& gpu, const Solid& solid, SceneMesh* mesh)
{
    mesh->triangles = triangles_of(solid);
    mesh->drawn = solid.drawn;
    std::vector<uint8_t> bytes(mesh->triangles.size() * kTexturedStride);
    for (std::size_t i = 0; i < mesh->triangles.size(); ++i) {
        const std::size_t base = i * kTexturedStride;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            put_float(bytes, base + (axis * sizeof(float)), core::at(core::at(mesh->triangles, i), axis));
        }
        put_word(bytes, base + kTexturedColour, kGrey);
        put_float(bytes, base + kTexturedUv, 0.0F);
        put_float(bytes, base + kTexturedUv + sizeof(float), 0.0F);
    }
    void* data = nullptr;
    if (gpu.create_vertex_buffer(static_cast<uint32_t>(bytes.size()), 0, kFvfTextured, value::kPoolDefault,
                                 &mesh->vertices) != value::kResultOk ||
        gpu.lock_vertex_buffer(mesh->vertices, 0, 0, &data, 0) != value::kResultOk) {
        return false;
    }
    std::memcpy(data, bytes.data(), bytes.size());
    if (gpu.unlock_vertex_buffer(mesh->vertices) != value::kResultOk) {
        return false;
    }
    const rt::Geometry geometry{.vertices = mesh->vertices,
                                .vertex_offset = 0,
                                .vertex_stride = kTexturedStride,
                                .vertex_count = static_cast<uint32_t>(mesh->triangles.size()),
                                .position_offset = 0,
                                .indices = nullptr,
                                .index_offset = 0,
                                .index_count = 0,
                                .indices_32bit = false,
                                .strip = false,
                                .dynamic = false,
                                .uv_offset = kTexturedUv,
                                .uv_format = rt::kUvFloat2,
                                .colour_offset = kTexturedColour,
                                .colour_format = rt::kColourA8R8G8B8};
    mesh->id = rt::next_mesh_id();
    rt::ray_tracing()->add_mesh(mesh->id, geometry);
    mesh->material = rt::next_material_id();
    rt::Material surface;
    surface.colour = {static_cast<float>(core::at(solid.albedo, 0)), static_cast<float>(core::at(solid.albedo, 1)),
                      static_cast<float>(core::at(solid.albedo, 2)), 1.0F};
    surface.flags = rt::kOpaque;
    rt::ray_tracing()->set_material(mesh->material, surface);
    return true;
}

void release_solid(render::Gpu& gpu, SceneMesh* mesh)
{
    if (rt::ray_tracing() != nullptr) {
        if (mesh->id != 0) {
            rt::ray_tracing()->remove_mesh(mesh->id);
        }
        if (mesh->material != 0) {
            rt::ray_tracing()->remove_material(mesh->material);
        }
    }
    if (mesh->vertices != nullptr) {
        gpu.release_vertex_buffer(mesh->vertices);
    }
    *mesh = SceneMesh{};
}

// The red glow's material: a 2 x 2 texture all one red (its mean: the light's tint).
bool make_red_material(render::Gpu& gpu, render::GpuTexture** texture, rt::MaterialId* material)
{
    if (gpu.create_texture({.width = kTextureSide,
                            .height = kTextureSide,
                            .levels = 1,
                            .usage = 0,
                            .format = value::kFormatA8R8G8B8,
                            .pool = value::kPoolManaged},
                           texture) != value::kResultOk) {
        *texture = nullptr;
        return false;
    }
    render::GpuLockedRect locked;
    if (gpu.lock_texture(*texture, 0, &locked, nullptr, 0) != value::kResultOk) {
        return false;
    }
    const auto pitch = static_cast<std::size_t>(locked.pitch);
    const std::span<uint8_t> into(static_cast<uint8_t*>(locked.bits), pitch + (kTextureSide * kPixelBytes));
    for (uint32_t row = 0; row < kTextureSide; ++row) {
        for (uint32_t column = 0; column < kTextureSide; ++column) {
            put_word(into, (row * pitch) + (column * kPixelBytes), kRedTexel);
        }
    }
    gpu.unlock_texture(*texture, 0);
    *material = rt::next_material_id();
    rt::Material surface;
    surface.texture = *texture;
    surface.flags = rt::kTransparent;
    rt::ray_tracing()->set_material(*material, surface);
    return true;
}

// --- drawing it through the Gpu ----------------------------------------------------------------------------------

struct ColourVertex {
    std::array<float, 3> position{};
    uint32_t colour = 0;
};

constexpr std::size_t kMatrixFloats = 16;
using Matrix = std::array<float, kMatrixFloats>;
struct Matrices {
    Matrix view{};
    Matrix projection{};
};
Matrices matrices_for(const Vec3& eye)
{
    Matrices out;
    maths::matrix_look_at_rh(out.view, floats(eye), floats(kAt), floats(kUp));
    const double width = 2.0 * kNearZ * kHalfFovTan;
    const double height = width * static_cast<double>(kTargetHeight) / static_cast<double>(kTargetWidth);
    maths::matrix_perspective_rh(out.projection, static_cast<float>(width), static_cast<float>(height), kNearZ, kFarZ);
    return out;
}

// (round DB) The camera draw_scene and view_drawn use: kEye, but for the decal layers' grazing view.
Vec3& scene_eye()
{
    static Vec3 eye = kEye;
    return eye;
}

void draw_scene(render::Gpu& gpu, std::span<const SceneMesh> meshes)
{
    using render::GpuRenderState;
    using render::GpuStageState;
    gpu.set_viewport({.x = 0, .y = 0, .width = kTargetWidth, .height = kTargetHeight, .min_z = 0.0F, .max_z = 1.0F});
    const Matrices matrices = matrices_for(scene_eye());
    constexpr Matrix kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    gpu.set_transform(render::GpuTransform::kWorld, kIdentity.data());
    gpu.set_transform(render::GpuTransform::kView, matrices.view.data());
    gpu.set_transform(render::GpuTransform::kProjection, matrices.projection.data());
    gpu.set_render_state(GpuRenderState::kZEnable, 1);
    gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
    gpu.set_render_state(GpuRenderState::kLighting, 0);
    gpu.set_render_state(GpuRenderState::kCullMode, value::kCullNone);
    gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    gpu.set_vertex_format(kFvfColour);
    gpu.set_texture(0, nullptr);
    gpu.set_stage_state(0, GpuStageState::kColourOp, value::kOpSelectArg1);
    gpu.set_stage_state(0, GpuStageState::kColourArg1, value::kArgDiffuse);
    gpu.set_stage_state(0, GpuStageState::kAlphaOp, value::kOpSelectArg1);
    gpu.set_stage_state(0, GpuStageState::kAlphaArg1, value::kArgDiffuse);
    for (const SceneMesh& mesh : meshes) {
        std::vector<ColourVertex> vertices;
        vertices.reserve(mesh.triangles.size());
        for (const std::array<float, 3>& position : mesh.triangles) {
            vertices.push_back({.position = position, .colour = mesh.drawn});
        }
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(vertices.size() / 3),
                             vertices.data(), sizeof(ColourVertex));
    }
}

// (round UNITS) The lamp-in-the-air case's level fog: the level's own fog (replaced by the pass - an even medium of
// Koschmieder's extinction for its distances), black - no light of its own -, from the eye to kFogHazeEnd. (Before, the
// case drew the haze - a 100-metre "fog" in shafts mode; a level without fog now has the weather's air alone.)
bool& lamp_fog()
{
    static bool on = false;
    return on;
}

rt::ViewDrawn view_drawn()
{
    const Matrices matrices = matrices_for(scene_eye());
    rt::ViewDrawn view;
    constexpr std::size_t kSide = 4;
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            core::at(core::at(view.camera.view, row), column) = core::at(matrices.view, (row * kSide) + column);
            core::at(core::at(view.camera.projection, row), column) =
                core::at(matrices.projection, (row * kSide) + column);
        }
    }
    view.camera.position = floats(scene_eye());
    view.rect = {0, 0, kTargetWidth, kTargetHeight};
    view.depth_range = {0.0F, 1.0F};
    if (lamp_fog()) {
        view.fog = {.on = true, .start = 0.0F, .end = render::vulkan::kFogHazeEnd, .colour = {0.0F, 0.0F, 0.0F}};
    }
    return view;
}

struct Targets {
    GpuSurface* colour = nullptr;
    GpuSurface* depth = nullptr;
    GpuSurface* resolved = nullptr;
};
bool make_targets(render::Gpu& gpu, uint32_t samples, Targets* out)
{
    const render::GpuSurfaceDesc colour{.width = kTargetWidth,
                                        .height = kTargetHeight,
                                        .format = value::kFormatX8R8G8B8,
                                        .samples = samples,
                                        .quality = 0,
                                        .lockable_or_discard = samples == 0};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    render::GpuSurfaceDesc resolved = colour;
    resolved.samples = 0;
    resolved.lockable_or_discard = true;
    return gpu.create_render_target(colour, &out->colour) == value::kResultOk &&
           gpu.create_depth_surface(depth, &out->depth) == value::kResultOk &&
           (samples == 0 || gpu.create_render_target(resolved, &out->resolved) == value::kResultOk);
}

void release_targets(render::Gpu& gpu, const Targets& targets)
{
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth, targets.resolved}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
}

bool read_colour(render::Gpu& gpu, const Targets& targets, std::vector<uint8_t>* texels)
{
    GpuSurface* read_from = targets.colour;
    if (targets.resolved != nullptr) {
        if (gpu.copy_surface(targets.colour, nullptr, targets.resolved, nullptr, value::kFilterNone) !=
            value::kResultOk) {
            return false;
        }
        read_from = targets.resolved;
    }
    return render::vulkan::read_surface(read_from, texels) &&
           texels->size() == static_cast<std::size_t>(kTargetWidth) * kTargetHeight * kPixelBytes;
}

// A frame: the record given (the instances, an ambient light, `points`), cleared, the scene drawn, the listeners
// (draw_viewport's call). Returns the lights passes recorded.
uint64_t draw_frame(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes,
                    std::span<const rt::Light> points, uint64_t frame, bool world = false,
                    const rt::ObjectLight* object_light = nullptr)
{
    use_points(points);
    rt::FrameRecord& record = rt::frame_record();
    record = rt::FrameRecord{};
    record.frame = frame;
    constexpr std::array<std::array<float, 4>, 3> kIdentityRows{
        {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}};
    for (const SceneMesh& mesh : meshes) {
        record.instances.push_back(
            {.mesh = mesh.id, .material = mesh.material, .flags = mesh.flags, .object_to_world = kIdentityRows});
        // (round O) an object's lights, as render_pc/pc_instance.cpp records them
        if (object_light != nullptr && (mesh.flags & rt::kObject) != 0U) {
            record.instances.back().light = static_cast<uint32_t>(record.object_lights.size());
            record.object_lights.push_back(*object_light);
        }
    }
    record.lights.push_back({.kind = rt::Light::Kind::kAmbient, .colour = {0.1F, 0.1F, 0.15F}});
    for (const rt::Light& light : points) {
        record.lights.push_back(light);
    }
    gpu.begin_scene();
    rt::ray_tracing()->begin_frame(record);
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    gpu.set_viewport({.x = 0, .y = 0, .width = kTargetWidth, .height = kTargetHeight, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, kClearColour, 1.0F, 0);
    draw_scene(gpu, meshes);
    const uint64_t before = render::vulkan::rt_lights_passes();
    rt::opaque_view_drawn(view_drawn());
    if (world) {
        rt::world_view_drawn(view_drawn()); // (the volumetric fog's)
    }
    const uint64_t passes = render::vulkan::rt_lights_passes() - before;
    gpu.end_scene();
    gpu.present();
    return passes;
}

Rgb pixel_at(const std::vector<uint8_t>& texels, int x, int y)
{
    const std::size_t at = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * kPixelBytes;
    return {core::at(texels, at + 2) / kByteRange, core::at(texels, at + 1) / kByteRange,
            core::at(texels, at) / kByteRange};
}

Rgb drawn_colour(uint32_t argb)
{
    return {static_cast<double>((argb >> 16U) & 0xFFU) / kByteRange,
            static_cast<double>((argb >> 8U) & 0xFFU) / kByteRange, static_cast<double>(argb & 0xFFU) / kByteRange};
}

render::vulkan::RtLightSettings settings_for(bool on, unsigned shadowed)
{
    render::vulkan::RtLightSettings settings;
    settings.on = on;
    settings.strength = kStrength;
    settings.shadowed = shadowed;
    // (round LD2: the lamps pass lights the views not lit per surface - these cases')
    return settings;
}

// What a frame's colours are against: every pixel exactly as drawn (nothing added).
int pixels_changed(const std::vector<uint8_t>& texels, const View& view)
{
    int changed = 0;
    for (int y = 0; y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            const Seen seen = seen_at(view, x, y);
            if (seen.solid == kNoSurface) {
                continue;
            }
            const Rgb drawn = drawn_colour(core::at(kScene, seen.solid - 1).drawn);
            const Rgb got = pixel_at(texels, x, y);
            for (std::size_t c = 0; c < 3; ++c) {
                if (std::lround(core::at(got, c) * kByteRange) != std::lround(core::at(drawn, c) * kByteRange)) {
                    ++changed;
                    break;
                }
            }
        }
    }
    return changed;
}

// The frame against the reference: the clear-cut pixels within the tolerance. Returns false when the frame failed.
struct Compared {
    int clear_cut = 0;
    int wrong = 0;
    int lit_floor = 0;
    int shadowed_floor = 0;
    double worst = 0.0;
    double red = 0.0;   // the lit floor's added light, summed per channel
    double green = 0.0;
};
Compared compare(const std::vector<uint8_t>& texels, const View& view, std::span<const Lamp> lamps, unsigned traced,
                 int tolerance)
{
    Compared out;
    std::vector<Seen> seen(static_cast<std::size_t>(kColumns) * kRows);
    std::vector<Answer> answers(seen.size());
    for (int y = 0; y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            const std::size_t at = (static_cast<std::size_t>(y) * kColumns) + static_cast<std::size_t>(x);
            core::at(seen, at) = seen_at(view, x, y);
            if (core::at(seen, at).solid != kNoSurface) {
                core::at(answers, at) = answer_at(core::at(seen, at), lamps, traced);
            }
        }
    }
    for (int y = kClearCut; y < kRows - kClearCut; ++y) {
        for (int x = kClearCut; x < kColumns - kClearCut; ++x) {
            const std::size_t at = (static_cast<std::size_t>(y) * kColumns) + static_cast<std::size_t>(x);
            const Seen& here = core::at(seen, at);
            if (here.solid == kNoSurface) {
                continue;
            }
            bool clear = true;
            for (int dy = -kClearCut; dy <= kClearCut && clear; ++dy) {
                for (int dx = -kClearCut; dx <= kClearCut && clear; ++dx) {
                    const std::size_t other = (static_cast<std::size_t>(y + dy) * kColumns) + static_cast<std::size_t>(x + dx);
                    clear = core::at(seen, other).solid == here.solid && core::at(seen, other).normal == here.normal &&
                            core::at(answers, other).blocked == core::at(answers, at).blocked &&
                            !core::at(answers, other).close;
                }
            }
            // (round SHEETS) A box drawn where the rays have none (cut out everywhere - the case's raster draws it whole):
            // where the camera ray, past it, meets the floor within the pass's match of the depth's point (vulkan_rt_scene.h
            // camera_face: 1 + 2 % of the distance - ReSTIR DI's primary's), the pass's surface there is the floor's, not
            // the box's the case drew - the scene contradicts itself there (the box's front face's lowest row, a unit over
            // the floor); not a clear-cut pixel
            if (clear && here.solid == 2 && box_through() >= 1.0) {
                const Vec3 ray = normalised(minus(here.point, view.eye));
                const Hit floor = intersect(core::at(kScene, 0), view.eye, ray);
                clear = !(std::abs(floor.distance - here.distance) <= 1.0 + (0.02 * here.distance));
            }
            if (!clear) {
                continue;
            }
            ++out.clear_cut;
            const Answer& answer = core::at(answers, at);
            const Rgb drawn = drawn_colour(core::at(kScene, here.solid - 1).drawn);
            const Rgb got = pixel_at(texels, x, y);
            bool bad = false;
            for (std::size_t c = 0; c < 3; ++c) {
                // (round PT-B: a seen-through box is no surface the pass's camera ray finds - its lamps' light is its
                // light store's, rt_relit_world lit_per_pixel: nothing added here)
                const bool unowned = here.solid == 2 && box_through() > 0.0 && box_through() < 1.0;
                const double added = unowned ? 0.0 : std::max(0.0, core::at(answer.added, c));
                const double expected = std::min(1.0, core::at(drawn, c) + added); // (round F: light added, no screen)
                const double error = std::abs(core::at(got, c) - expected) * kByteRange;
                out.worst = std::max(out.worst, error);
                bad = bad || error > tolerance;
            }
            out.wrong += bad ? 1 : 0;
            const double light = (core::at(answer.added, 0) + core::at(answer.added, 1) + core::at(answer.added, 2));
            if (here.solid == 1 && y_of(here.normal) > 0.5 && light > 0.0) {
                out.red += core::at(got, 0) - core::at(drawn, 0);
                out.green += core::at(got, 1) - core::at(drawn, 1);
            }
            if (here.solid == 1 && y_of(here.normal) > 0.5 && !answer.blocked.empty()) {
                const bool any_blocked = std::ranges::any_of(answer.blocked, [](bool b) { return b; });
                out.shadowed_floor += any_blocked ? 1 : 0;
                out.lit_floor += any_blocked ? 0 : 1;
            }
        }
    }
    return out;
}

// One case: the frame drawn with `points` and `emitters`, compared with the reference for `lamps`.
Compared run_case(render::Gpu& gpu, std::span<const SceneMesh> meshes, uint32_t samples, std::span<const rt::Light> points,
                  std::span<const Lamp> lamps, unsigned traced, uint64_t* passes, std::vector<uint8_t>* texels)
{
    Targets targets;
    Compared compared;
    *passes = 0;
    if (make_targets(gpu, samples, &targets)) {
        *passes = draw_frame(gpu, targets, meshes, points, 1);
        if (read_colour(gpu, targets, texels)) {
            compared = compare(*texels, view_from(kEye), lamps, traced,
                               samples == 0 ? kTolerance : kToleranceSampled);
        }
    }
    release_targets(gpu, targets);
    return compared;
}

constexpr Vec3 kLampAt{-45.0, 40.0, 10.0};
constexpr double kLampReach = 400.0;

void run_point(render::Gpu& gpu, std::span<const SceneMesh> meshes, uint32_t samples, Tally* tally)
{
    text::print("a point light beside the box (%s):\n", samples == 0 ? "one sample" : "four samples, resolved");
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    const std::array<Lamp, 1> lamps{point_lamp(kLampAt, {1.0, 0.9, 0.7}, kLampReach)};
    uint64_t passes = 0;
    std::vector<uint8_t> texels;
    const Compared got = run_case(gpu, meshes, samples, points, lamps, 4, &passes, &texels);
    tally->check(passes == 1, text::format("the pass recorded (%llu)", static_cast<unsigned long long>(passes)));
    tally->check(got.clear_cut > 5000 && got.wrong == 0,
                 text::format("%d clear-cut pixels as the processor's lamp light, %d wrong (worst %.2f of 255)",
                              got.clear_cut, got.wrong, got.worst));
    tally->check(got.lit_floor >= kMinLit && got.shadowed_floor >= kMinShadowed,
                 text::format("the floor lit (%d) and in the box's shadow (%d)", got.lit_floor, got.shadowed_floor));
}

void run_emitter(render::Gpu& gpu, std::span<const SceneMesh> meshes, rt::MaterialId red, Tally* tally)
{
    text::print("a red glow (the level's emitter, its material's texture red):\n");
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    rt::LevelEmitters level;
    level.serial = 1;
    constexpr float kSize = 6.0F;
    constexpr float kCore = 30.0F;
    level.emitters.push_back({.position = floats(kLampAt), .size = kSize, .colour = {1.0F, 1.0F, 1.0F},
                              .intensity = 1.2F, .reach = static_cast<float>(kLampReach), .material = red,
                              .kind = rt::EmitterKind::kGlow, .core = kCore});
    rt::set_level_emitters(level);
    // the texture's mean: (1, 0x20 / 0xFF, 0x20 / 0xFF), its brightest channel 1
    constexpr double kTintGreen = 32.0 / 255.0;
    const std::array<Lamp, 1> lamps{
        {{.position = kLampAt, .size = kSize, .light = {1.2, 1.2 * kTintGreen, 1.2 * kTintGreen}, .reach = kLampReach,
          .core = kCore}}};
    uint64_t passes = 0;
    std::vector<uint8_t> texels;
    const Compared got = run_case(gpu, meshes, 0, {}, lamps, 4, &passes, &texels);
    tally->check(passes == 1 && got.clear_cut > 5000 && got.wrong == 0,
                 text::format("%d clear-cut pixels as the processor's red glow, %d wrong (worst %.2f of 255)",
                              got.clear_cut, got.wrong, got.worst));
    tally->check(got.red > 4.0 * got.green && got.red > 1.0,
                 text::format("the floor lit red (red %.1f, green %.1f added)", got.red, got.green));
    rt::set_level_emitters({});
}

void run_two(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("two lamps, one traced (rt_lights_shadowed=1):\n");
    render::vulkan::set_rt_light_settings(settings_for(true, 1));
    rt::set_level_emitters({});
    constexpr Vec3 kOther{50.0, 25.0, -40.0};
    const std::array<rt::Light, 2> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kLampAt),
                                            .radius = static_cast<float>(kLampReach)},
                                           {.kind = rt::Light::Kind::kPoint,
                                            .colour = {0.3F, 0.4F, 0.8F},
                                            .position = floats(kOther),
                                            .radius = 300.0F}}};
    const std::array<Lamp, 2> lamps{point_lamp(kLampAt, {1.0, 0.9, 0.7}, kLampReach),
                                    point_lamp(kOther, {0.3, 0.4, 0.8}, 300.0)};
    uint64_t passes = 0;
    std::vector<uint8_t> texels;
    const Compared got = run_case(gpu, meshes, 0, points, lamps, 1, &passes, &texels);
    tally->check(passes == 1 && got.clear_cut > 3000 && got.wrong == 0,
                 text::format("%d clear-cut pixels as the processor's, %d wrong (worst %.2f of 255)", got.clear_cut,
                              got.wrong, got.worst));
}

// (round SHEETS - vulkan_rt_scene.h camera_face: one normal for every pass that starts rays from the camera's surface)
// A thin post standing on the floor, 1 - 2 pixels wide on the screen, a lamp low in front of it: the post's face toward
// the camera faces the lamp, the floor round it (seen on both sides of the strip) faces up - away from a lamp below the
// post's middle. The lamps' light on the strip's pixels must be the processor's for the post's own face. Before, the pass
// took the normal from the neighbouring depths: on a strip one pixel wide both neighbours across it are the floor behind,
// so the post took a normal of the floor's (the pixels a lamp lights by its face got little or nothing - Training's glass
// box: the panes' frames, 1 - 2 pixels wide, lit by the background's normal).
const Solid kPost{.low = {59.6, 0.0, 59.6}, .high = {60.4, 50.0, 60.4}, .albedo = {0.7, 0.7, 0.7}, .drawn = 0xFF303030};
constexpr Vec3 kPostLampAt{60.0, 12.0, 150.0};
constexpr double kPostLampLight = 2.0;

// What a ray meets among the floor, the box and the post: the solid (1, 2 the scene's, 3 the post) and its face.
Seen seen_with_post(const View& view, double px, double py)
{
    Seen seen = seen_at(view, px, py);
    const double ndc_x = (2.0 * px / kTargetWidth) - 1.0;
    const double ndc_y = 1.0 - (2.0 * py / kTargetHeight);
    const Vec3 direction = normalised(
        step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height), view.back, -1.0));
    const Hit hit = intersect(kPost, view.eye, direction);
    if (hit.distance < (seen.solid == kNoSurface ? kNoHit : seen.distance)) {
        seen = {.solid = kScene.size() + 1, .normal = hit.normal, .point = step(view.eye, direction, hit.distance),
                .distance = hit.distance};
    }
    return seen;
}

// The lamp's light added on the post's surface at `seen` taken with `normal` (strength x linear albedo x light).
double post_added(const Seen& seen, const Vec3& normal, std::size_t channel)
{
    const Vec3 to = minus(kPostLampAt, seen.point);
    const double dist = length_of(to);
    const double facing = dot(normal, normalised(to));
    if (!(facing > 0.0)) {
        return 0.0;
    }
    constexpr double kReach = 400.0;
    const double light = kPostLampLight * falloff(dist, static_cast<double>(rt::kPointCoreShare) * kReach, kReach) * facing;
    return static_cast<double>(kStrength) * render::rt::linear_from_display(core::at(kPost.albedo, channel)) * light;
}

bool make_cutout_material(render::Gpu& gpu, uint32_t texel, const Rgb& albedo, render::GpuTexture** texture,
                          rt::MaterialId* material);

// (round PANES - vulkan_rt_scene.h depth_triangle) `thin_cover`: the post drawn by the raster as before but a cut-out for
// the rays whose texels' alpha is under its alpha test's reference - the rays' drawn rule leaves it out where the raster
// drew it (Training's glass box: a pane's border where the two decide differently). Its face is still the triangle the
// depth's point lies on (no opacity micromap in the check: the triangle is a candidate).
void run_strip(render::Gpu& gpu, std::span<const SceneMesh> scene, Tally* tally, bool thin_cover)
{
    if (thin_cover) {
        text::print("the strip where the rays' drawn rule leaves the post out (a cut-out, alpha 0.38 under 0.5):\n");
    } else {
        text::print("a strip one or two pixels wide (a thin post, a lamp in front of it):\n");
    }
    SceneMesh post;
    if (!make_solid(gpu, kPost, &post)) {
        tally->check(false, "the post made");
        release_solid(gpu, &post);
        return;
    }
    render::GpuTexture* cover_texture = nullptr;
    rt::MaterialId cover = 0;
    if (thin_cover) {
        constexpr uint32_t kThinWhite = 0x60FFFFFFU; // alpha 96: 0.376 - under the alpha test's reference, 0.5
        if (!make_cutout_material(gpu, kThinWhite, kPost.albedo, &cover_texture, &cover)) {
            tally->check(false, "the post's cut-out material made");
            release_solid(gpu, &post);
            return;
        }
        post.material = cover;
        post.flags = rt::kWorld | rt::kAlphaTested | rt::kCastsShadow;
    }
    std::vector<SceneMesh> meshes(scene.begin(), scene.end());
    meshes.push_back(post);
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    const auto light = static_cast<float>(kPostLampLight);
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {light, light, light},
                                            .position = floats(kPostLampAt),
                                            .radius = 400.0F}}};
    Targets targets;
    std::vector<uint8_t> texels;
    uint64_t passes = 0;
    bool read = false;
    if (make_targets(gpu, 0, &targets)) {
        passes = draw_frame(gpu, targets, meshes, points, 1);
        read = read_colour(gpu, targets, &texels);
    }
    release_targets(gpu, targets);
    release_solid(gpu, &post);
    if (cover != 0) {
        rt::ray_tracing()->remove_material(cover);
        gpu.release_texture(cover_texture);
    }
    const View view = view_from(kEye);
    const Vec3 up{0.0, 1.0, 0.0};
    constexpr double kInside = 0.25; // (a pixel counts where its centre's neighbourhood is all on the post's face)
    int strip = 0;
    int widest = 0;
    int wrong = 0;
    int telling = 0; // (pixels where a normal of the floor's would be off by far more than the tolerance)
    double worst = 0.0;
    for (int y = 0; read && y < kRows; ++y) {
        int in_row = 0;
        for (int x = 0; x < kColumns; ++x) {
            const Seen here = seen_with_post(view, x, y);
            if (here.solid != kScene.size() + 1) {
                continue;
            }
            bool inside = true;
            for (const std::array<double, 2>& o : {std::array<double, 2>{-kInside, 0.0}, {kInside, 0.0}, {0.0, -kInside},
                                                   {0.0, kInside}}) {
                const Seen beside = seen_with_post(view, x + o[0], y + o[1]);
                inside = inside && beside.solid == here.solid && beside.normal == here.normal;
            }
            ++in_row;
            if (!inside) {
                continue;
            }
            ++strip;
            const Rgb drawn = drawn_colour(kPost.drawn);
            const Rgb got = pixel_at(texels, x, y);
            bool bad = false;
            bool tells = false;
            for (std::size_t c = 0; c < 3; ++c) {
                const double added = post_added(here, here.normal, c);
                const double expected = std::min(1.0, core::at(drawn, c) + added);
                const double error = std::abs(core::at(got, c) - expected) * kByteRange;
                worst = std::max(worst, error);
                bad = bad || error > kTolerance;
                tells = tells || std::abs(added - post_added(here, up, c)) * kByteRange > 4.0 * kTolerance;
            }
            wrong += bad ? 1 : 0;
            telling += tells ? 1 : 0;
        }
        widest = std::max(widest, in_row);
    }
    constexpr int kLeastStrip = 30;
    constexpr int kMostWide = 3;
    tally->check(read && passes == 1 && strip >= kLeastStrip && widest <= kMostWide && telling >= kLeastStrip,
                 text::format("the strip: %d pixels well on the post's face (at most %d across a row), %d of them where "
                              "the floor's normal would be off",
                              strip, widest, telling));
    tally->check(read && strip > 0 && wrong == 0,
                 text::format("the lamp's light on the strip by the post's own face: %d of %d wrong (worst %.2f of 255)",
                              wrong, strip, worst));
}

// (added for the cut-outs - the one lighting path's ray test, vulkan_rt_scene.h cutout_rays_glsl) The box made a cut-out
// caster (alpha tested, its texels white x its albedo): with every texel's alpha 0 the lamp's light goes through it - the
// floor it shadowed lit, as a scene without it -, with every texel's alpha 255 it shadows as the solid box did.
// A material of one texel colour (A8R8G8B8 `texel` everywhere) x `albedo`, its flags, blend and alpha reference from
// `given` - its texels' least alpha as the backend reads them (as render_pc's material_of sets it); `made`: the material
// set.
bool make_texture_material(render::Gpu& gpu, uint32_t texel, const Rgb& albedo, const rt::Material& given,
                           render::GpuTexture** texture, rt::MaterialId* material, rt::Material* made)
{
    if (gpu.create_texture({.width = kTextureSide,
                            .height = kTextureSide,
                            .levels = 1,
                            .usage = 0,
                            .format = value::kFormatA8R8G8B8,
                            .pool = value::kPoolManaged},
                           texture) != value::kResultOk) {
        *texture = nullptr;
        return false;
    }
    render::GpuLockedRect locked;
    if (gpu.lock_texture(*texture, 0, &locked, nullptr, 0) != value::kResultOk) {
        return false;
    }
    const auto pitch = static_cast<std::size_t>(locked.pitch);
    const std::span<uint8_t> into(static_cast<uint8_t*>(locked.bits), pitch + (kTextureSide * kPixelBytes));
    for (uint32_t row = 0; row < kTextureSide; ++row) {
        for (uint32_t column = 0; column < kTextureSide; ++column) {
            put_word(into, (row * pitch) + (column * kPixelBytes), texel);
        }
    }
    gpu.unlock_texture(*texture, 0);
    *material = rt::next_material_id();
    rt::Material surface = given;
    surface.texture = *texture;
    surface.colour = {static_cast<float>(core::at(albedo, 0)), static_cast<float>(core::at(albedo, 1)),
                      static_cast<float>(core::at(albedo, 2)), 1.0F};
    const rt::TexelAlpha texels = rt::ray_tracing()->texture_alpha(*texture);
    surface.least_texel_alpha = texels.known ? static_cast<float>(texels.least) / 255.0F : 0.0F;
    rt::ray_tracing()->set_material(*material, surface);
    *made = surface;
    return true;
}

bool make_cutout_material(render::Gpu& gpu, uint32_t texel, const Rgb& albedo, render::GpuTexture** texture,
                          rt::MaterialId* material)
{
    rt::Material given;
    given.flags = rt::kAlphaTested;
    given.alpha_ref = 0.5F;
    rt::Material made;
    return make_texture_material(gpu, texel, albedo, given, texture, material, &made);
}

void run_cutout(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("the box a cut-out caster (alpha tested):\n");
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    const std::array<Lamp, 1> lamps{point_lamp(kLampAt, {1.0, 0.9, 0.7}, kLampReach)};
    constexpr uint32_t kHole = 0x00FFFFFFU;  // white, alpha 0: every texel cut away
    constexpr uint32_t kSolid = 0xFFFFFFFFU; // white, alpha 255: every texel kept
    for (const uint32_t texel : {kHole, kSolid}) {
        render::GpuTexture* texture = nullptr;
        rt::MaterialId material = 0;
        if (!make_cutout_material(gpu, texel, core::at(kScene, 1).albedo, &texture, &material)) {
            tally->check(false, "the cut-out material made");
            return;
        }
        std::vector<SceneMesh> cut(meshes.begin(), meshes.end());
        core::at(cut, 1).material = material;
        core::at(cut, 1).flags = rt::kWorld | rt::kAlphaTested | rt::kCastsShadow;
        const bool hole = texel == kHole;
        box_through() = hole ? 1.0 : 0.0;
        uint64_t passes = 0;
        std::vector<uint8_t> texels;
        const Compared got = run_case(gpu, cut, 0, points, lamps, 4, &passes, &texels);
        box_through() = 0.0;
        // (added by lighting round 4) the relit level's probe rays (RayTracing::probe_many): through the cut-out's holes
        // when they ask for the cut-outs (ProbeRequest::cutouts - the same test), solid without; a ray at the box's side
        const std::array<rt::ProbeRequest, 2> probes{{
            {.origin = {-45.0F, 15.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 200.0F,
             .cull_mask = rt::kRelitWorldMask, .cutouts = true},
            {.origin = {-45.0F, 15.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 200.0F,
             .cull_mask = rt::kRelitWorldMask, .cutouts = false},
        }};
        std::vector<rt::ProbeResult> probed;
        rt::ray_tracing()->probe_many(probes, &probed);
        constexpr float kBoxSide = 35.0F; // (from x -45 to the box's side at -10)
        const auto at_box = [&](std::size_t index) {
            return probed.size() == probes.size() && core::at(probed, index).hit &&
                   std::abs(core::at(probed, index).distance - kBoxSide) < 0.5F;
        };
        const bool passed = probed.size() == probes.size() && core::at(probed, 0).traced && !core::at(probed, 0).hit;
        tally->check(hole ? (passed && at_box(1)) : (at_box(0) && at_box(1)),
                     hole ? "the probe's rays: through the cut-out's holes when they ask for the cut-outs, solid without"
                          : "the probe's rays: the solid texels stop them either way");
        if (hole) {
            tally->check(passes == 1 && got.clear_cut > 5000 && got.wrong == 0 && got.shadowed_floor == 0,
                         text::format("its texels' alpha 0: the lamp's light through it, as without it - %d clear-cut "
                                      "pixels, %d wrong (worst %.2f of 255), %d floor pixels shadowed",
                                      got.clear_cut, got.wrong, got.worst, got.shadowed_floor));
        } else {
            tally->check(passes == 1 && got.clear_cut > 5000 && got.wrong == 0 && got.shadowed_floor >= kMinShadowed,
                         text::format("its texels' alpha 255: it shadows as the solid box - %d clear-cut pixels, %d "
                                      "wrong (worst %.2f of 255), %d floor pixels shadowed",
                                      got.clear_cut, got.wrong, got.worst, got.shadowed_floor));
        }
        rt::ray_tracing()->remove_material(material);
        gpu.release_texture(texture);
    }
}

// (round PT-B - one class of each surface for every ray, rt_surface_class.h) The box drawn alpha-blended (blend mode 5,
// its alpha the texel's): with every texel's alpha 255 it is opaque in effect - its instance an opaque one, shadowing
// the lamp's light as the solid box in the lamps pass and stopping the relit bake's probe rays; with every texel's alpha
// 128 it is seen through - the lamps pass's shadow rays and the bake's rays take what it lets through, 1 - 128/255.
void run_blended(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("the box drawn alpha-blended (round PT-B):\n");
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    const std::array<Lamp, 1> lamps{point_lamp(kLampAt, {1.0, 0.9, 0.7}, kLampReach)};
    constexpr uint32_t kOpaqueWhite = 0xFFFFFFFFU; // alpha 255: drawn opaque
    constexpr uint32_t kHalfWhite = 0x80FFFFFFU;   // alpha 128: half seen through
    constexpr uint32_t kBlendAlpha = 5;
    constexpr double kHalfAlpha = 128.0 / 255.0;
    for (const uint32_t texel : {kOpaqueWhite, kHalfWhite}) {
        const bool opaque = texel == kOpaqueWhite;
        render::GpuTexture* texture = nullptr;
        rt::MaterialId material = 0;
        rt::Material surface;
        surface.blend = kBlendAlpha;
        surface.flags = rt::kTransparent | rt::kTextureAlpha;
        surface.alpha_ref = 1.0F / 255.0F;
        if (!make_texture_material(gpu, texel, core::at(kScene, 1).albedo, surface, &texture, &material, &surface)) {
            tally->check(false, "the blended material made");
            return;
        }
        const rt::SurfaceClass kind = rt::surface_class(surface, 1.0F);
        tally->check(opaque ? kind == rt::SurfaceClass::kBlendedOpaque : kind == rt::SurfaceClass::kSeenThrough,
                     text::format("its texels' alpha %s: the backend reads their least %.3f, class \"%s\"",
                                  opaque ? "255" : "128", static_cast<double>(surface.least_texel_alpha),
                                  rt::surface_class_name(kind)));
        std::vector<SceneMesh> cut(meshes.begin(), meshes.end());
        core::at(cut, 1).material = material;
        core::at(cut, 1).flags = rt::kWorld | rt::surface_instance_flags(kind, surface);
        const double through = opaque ? 0.0 : 1.0 - kHalfAlpha;
        box_through() = through;
        uint64_t passes = 0;
        std::vector<uint8_t> texels;
        const Compared got = run_case(gpu, cut, 0, points, lamps, 4, &passes, &texels);
        box_through() = 0.0;
        // the relit bake's probe rays (the one lighting path's test): the opaque box stops them; through the seen-through
        // one they go on, with its share
        const std::array<rt::ProbeRequest, 1> probes{{
            {.origin = {-45.0F, 15.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 200.0F,
             .cull_mask = rt::kRelitWorldMask, .cutouts = true},
        }};
        std::vector<rt::ProbeResult> probed;
        rt::ray_tracing()->probe_many(probes, &probed);
        constexpr float kBoxSide = 35.0F; // (from x -45 to the box's side at -10)
        const bool answered = probed.size() == probes.size() && core::at(probed, 0).traced;
        const rt::ProbeResult first = answered ? core::at(probed, 0) : rt::ProbeResult{};
        if (opaque) {
            tally->check(answered && first.hit && std::abs(first.distance - kBoxSide) < 0.5F,
                         text::format("the bake's probe ray stops at the opaque-in-effect box (%s at %.2f)",
                                      first.hit ? "hit" : "no hit", static_cast<double>(first.distance)));
        } else {
            // (the box's two sides each pass 1 - a: the ray crosses both)
            const double expected = through * through;
            tally->check(answered && !first.hit && std::abs(first.seen_through - expected) < 0.01,
                         text::format("the bake's probe ray through the seen-through box: share %.4f (expected %.4f, "
                                      "two sides of 1 - 128/255)",
                                      static_cast<double>(first.seen_through), expected));
        }
        tally->check(passes == 1 && got.clear_cut > 5000 && got.wrong == 0 && got.shadowed_floor >= kMinShadowed,
                     text::format("its texels' alpha %s: the lamps pass's shadow rays take %.3f of the light through it "
                                  "- %d clear-cut pixels, %d wrong (worst %.2f of 255), %d floor pixels in its shadow",
                                  opaque ? "255" : "128", through, got.clear_cut, got.wrong, got.worst,
                                  got.shadowed_floor));
        rt::ray_tracing()->remove_material(material);
        gpu.release_texture(texture);
    }
}

void run_off(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("off, and no lamp in view:\n");
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 1.0F, 1.0F},
                                            .position = floats(kLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    render::vulkan::set_rt_light_settings(settings_for(false, 4));
    uint64_t passes = 0;
    std::vector<uint8_t> texels;
    run_case(gpu, meshes, 0, points, {}, 4, &passes, &texels);
    const int changed_off = texels.empty() ? -1 : pixels_changed(texels, view_from(kEye));
    tally->check(passes == 0 && changed_off == 0,
                 text::format("rt_lights=0: no pass, every pixel as drawn (%d changed)", changed_off));
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    const std::array<rt::Light, 1> behind{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 1.0F, 1.0F},
                                            .position = {0.0F, 140.0F, 900.0F},
                                            .radius = 300.0F}}};
    run_case(gpu, meshes, 0, behind, {}, 4, &passes, &texels);
    const int changed_behind = texels.empty() ? -1 : pixels_changed(texels, view_from(kEye));
    tally->check(passes == 0 && changed_behind == 0,
                 text::format("a lamp behind the camera out of reach: no pass, every pixel as drawn (%d changed)",
                              changed_behind));
}

// (added by the time of day - engine/gfx/rt_daylight.h) The lamps with the clock: off at noon (every pixel as drawn), on
// at night (the processor's lamp light), half on at dusk (half its light); tod=level (the clock off) as before.
void run_time_of_day(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("the time of day (tod):\n");
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    uint64_t passes = 0;
    std::vector<uint8_t> texels;
    // noon: the lamps off
    rt::set_day_light({.on = true, .lamps = 0.0F});
    run_case(gpu, meshes, 0, points, {}, 4, &passes, &texels);
    const int changed = texels.empty() ? -1 : pixels_changed(texels, view_from(kEye));
    tally->check(changed == 0, text::format("  noon: the lamps off - every pixel as drawn (%d changed)", changed));
    // night and dusk: all of the lamp's light, and half
    constexpr std::array<double, 2> kLamps{1.0, 0.5};
    for (const double share : kLamps) {
        rt::set_day_light({.on = true, .lamps = static_cast<float>(share)});
        const std::array<Lamp, 1> lamps{point_lamp(kLampAt, {share * 1.0, share * 0.9, share * 0.7}, kLampReach)};
        const Compared got = run_case(gpu, meshes, 0, points, lamps, 4, &passes, &texels);
        tally->check(got.clear_cut > 5000 && got.wrong == 0,
                     text::format("  lamps %.1f: %d clear-cut pixels as the processor's lamp light x %.1f, %d wrong "
                                  "(worst %.2f of 255)",
                                  share, got.clear_cut, share, got.wrong, got.worst));
    }
    // tod=level: the lamps as the setting says
    rt::set_day_light({});
    const std::array<Lamp, 1> whole{point_lamp(kLampAt, {1.0, 0.9, 0.7}, kLampReach)};
    const Compared level = run_case(gpu, meshes, 0, points, whole, 4, &passes, &texels);
    tally->check(level.clear_cut > 5000 && level.wrong == 0,
                 text::format("  tod=level: the lamp's whole light as before (%d wrong)", level.wrong));
}

// --- (added by the volumetric light) the lamp in the air ----------------------------------------------------------------

constexpr int kFogFrames = 40;
constexpr Vec3 kFogLampAt{-30.0, 15.0, 0.0}; // (low beside the box: its shadow a wedge of the air behind it)
constexpr uint32_t kFineSteps = 512;
constexpr double kLeastLight = 1e-4;   // a texel the lamp lights at all (luma; the haze scatters forward - from the side
                                       // a lamp's cone is faint: changed by the physical air)
constexpr double kShadowed = 0.85;     // the shadowed march under this share of the unshadowed: across the box's shadow
constexpr double kLit = 0.99;          // ... over this: in its open light
constexpr std::size_t kLeastTexels = 40;
constexpr double kMostRatio = 1.3;     // the device's mean over the march's
constexpr double kLeastRatio = 1.0 / kMostRatio;
constexpr double kDarker = 0.85;       // the shadowed texels' light under this share of the unshadowed march's

double luma_of(const Rgb& c) { return (0.2126 * core::at(c, 0)) + (0.7152 * core::at(c, 1)) + (0.0722 * core::at(c, 2)); }

// Whether the way from `at` to the lamp is blocked (the scene's solids; stopped its size short).
bool air_blocked(const Vec3& at, const Vec3& lamp, double size)
{
    const Vec3 to = minus(lamp, at);
    const double stop = length_of(to) - size;
    if (stop <= 0.0) {
        return false;
    }
    const Vec3 direction = normalised(to);
    return std::ranges::any_of(kScene, [&](const Solid& solid) { return intersect(solid, at, direction).distance <= stop; });
}

// The lamp's light the haze sends the eye along a view ray (the pass's thin haze: a linear "fog" from the camera to
// kFogHazeEnd whose light alone is added - the medium's colour x its light share x the shafts' share), unshadowed and
// shadowed by the scene.
struct AirLight {
    double open = 0.0;
    double shadowed = 0.0;
};
// (added by the street air) with `air` the street air too (rt_volume_light.h street_air over the floor's height): a
// second medium, its light the haze's per unit of light (vulkan_rt_fog.cpp's march: mixed by each segment's depth)
AirLight air_light(const View& view, double px, double py, const rt::Emitter& lamp, float scale,
                   const rt::StreetAir& air = {})
{
    const Seen seen = seen_at(view, px, py);
    const double ndc_x = (2.0 * px / kTargetWidth) - 1.0;
    const double ndc_y = 1.0 - (2.0 * py / kTargetHeight);
    const Vec3 direction = normalised(
        step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height), view.back, -1.0));
    const double end = render::vulkan::kFogHazeEnd;
    const double last = seen.solid == kNoSurface ? end : std::min(seen.distance, end);
    const Vec3 lamp_at{core::at(lamp.position, 0), core::at(lamp.position, 1), core::at(lamp.position, 2)};
    const Rgb colour{core::at(lamp.colour, 0) * lamp.intensity * scale, core::at(lamp.colour, 1) * lamp.intensity * scale,
                     core::at(lamp.colour, 2) * lamp.intensity * scale};
    // (the sky's pixels: the shafts' sky share - vulkan_rt_fog.h kFogSkyShare)
    // (round UNITS - vulkan_rt_fog.cpp: the medium the weather's aerosol - its albedo -, the lamp's estimate x 1 / 4,
    // in shafts mode its share)
    const std::array<float, 3> albedo = rt::aerosol_albedo(rt::aerosol());
    const double albedo_luma = (0.2126 * core::at(albedo, 0)) + (0.7152 * core::at(albedo, 1)) + (0.0722 * core::at(albedo, 2));
    // (the level's fog replaced - all of its light on a surface; the haze's shafts mode its share; the sky's pixels theirs)
    const double share = seen.solid == kNoSurface ? render::vulkan::kFogSkyShare
                                                  : (lamp_fog() ? 1.0 : render::vulkan::kFogShaftShare);
    const double medium = 0.25 * albedo_luma * share;
    const double air_medium = medium;
    // (a level without fog: the weather's street air alone - kFogHazeEnd the grid's reach)
    const double sigma = lamp_fog() ? rt::level_fog_extinction(0.0F, static_cast<float>(end)) : 0.0;
    AirLight out;
    double kept = 1.0;
    for (uint32_t i = 0; i < kFineSteps; ++i) {
        const double s0 = last * i / kFineSteps;
        const double s1 = last * (i + 1) / kFineSteps;
        const double s = 0.5 * (s0 + s1);
        const double haze = sigma * (s1 - s0);
        const Vec3 at = step(view.eye, direction, s);
        // (the street air: its extinction at the point's height over the floor, y 0 - fine steps)
        const double street =
            air.height > 0.0 ? air.extinction * std::exp(-std::max(y_of(at), 0.0) / air.height) * (s1 - s0) : 0.0;
        const double e = std::exp(-(haze + street));
        const Vec3 to = minus(lamp_at, at);
        const double d = length_of(to);
        // (the phase: the weather's aerosol's - rt_volume_light.h medium_phase)
        const double open = luma_of(colour) * falloff(d, lamp.core, lamp.reach);
        const double shaped = rt::medium_phase(dot(direction, normalised(to)), rt::aerosol().g);
        const double light =
            open * ((haze * medium * shaped) + (street * air_medium * shaped)) / std::max(haze + street, 1e-12);
        out.open += kept * (1.0 - e) * light;
        if (!air_blocked(at, lamp_at, lamp.size)) {
            out.shadowed += kept * (1.0 - e) * light;
        }
        kept *= e;
    }
    return out;
}

void run_fog_lamp(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    namespace vk = render::vulkan;
    text::print("the lamp in the air (the level's fog lit by the light list's lamp, the box's shadow in it):\n");
    vk::set_rt_light_settings(settings_for(true, 4));
    // (round WF: the air is lit by the light list - the frame's point light there as the lighting state switches it: its
    // lamps on; round ONESUN: the state's own - the emitters hold no copy of the level's own time's)
    rt::LevelEmitters lamps_on;
    lamps_on.serial = 1;
    rt::set_level_emitters(std::move(lamps_on));
    rt::set_day_light({.on = true, .own_time = true, .lamps = 1.0F});
    // (round FW: lamps light the air only where the light is physical - a relit world with current data; its sun none)
    rt::set_cel_world({.relit = true, .sun = {0.0F, 0.0F, 0.0F}, .toward = {0.0F, 1.0F, 0.0F}});
    vk::RtFogSettings fog;
    fog.on = true;
    fog.haze = true;
    fog.scale = 2; // (the texels' 2 x 2 blocks below)
    vk::set_rt_fog_settings(fog);
    lamp_fog() = true; // (round UNITS: the level's fog, lit by the lamp; the clear day's street air with it, over the floor)
    rt::set_baked_sun({.scene = 1, .found = false, .ground = 0.0F, .ground_known = true});
    const rt::StreetAir mist = rt::street_air(rt::aerosol_for(rt::Weather::kClear), {});
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kFogLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    Targets targets;
    const bool made = make_targets(gpu, 0, &targets);
    tally->check(made, "  the targets made (a depth the fog can read)");
    const uint64_t fog_before = vk::rt_fog_passes();
    for (int frame = 0; made && frame < kFogFrames; ++frame) {
        draw_frame(gpu, targets, meshes, points, static_cast<uint64_t>(frame) + 1, true);
    }
    const uint64_t fog_passes = vk::rt_fog_passes() - fog_before;
    tally->check(fog_passes == kFogFrames,
                 text::format("  the fog's pass recorded each frame (%llu)", static_cast<unsigned long long>(fog_passes)));
    vk::RtFogTexels history;
    vk::RtFogLights lamps;
    bool read = false;
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        read = made && vk::read_rt_fog_image(state, {0, 0, kTargetWidth, kTargetHeight}, vk::RtFogImage::kHistory, &history);
        lamps = vk::rt_fog_lights_locked(state);
    }
    tally->check(read && lamps.lamps.size() == 1, text::format("  the history read back, the lamps' set (%zu; the frame's pre-exposure %g, the lamps' scale %g)", lamps.lamps.size(), static_cast<double>(rt::frame_pre_exposure()), static_cast<double>(lamps.scale)));
    if (read && lamps.lamps.size() == 1) {
        const View view = view_from(kEye);
        double shadowed_device = 0.0;
        double shadowed_march = 0.0;
        double shadowed_open = 0.0;
        double lit_device = 0.0;
        double lit_march = 0.0;
        std::size_t shadowed = 0;
        std::size_t lit = 0;
        for (uint32_t y = 0; y < history.height; ++y) {
            for (uint32_t x = 0; x < history.width; ++x) {
                // (the texel's 2 x 2 block, marched a pixel at a time: its middle)
                const AirLight want =
                    air_light(view, (2.0 * x) + 0.5, (2.0 * y) + 0.5, lamps.lamps.front(), lamps.scale, mist);
                const std::array<float, 4>& got = core::at(history.texels, (static_cast<std::size_t>(y) * history.width) + x);
                const double device = luma_of({core::at(got, 0), core::at(got, 1), core::at(got, 2)});
                if (!(want.open > kLeastLight)) {
                    continue;
                }
                if (want.shadowed < kShadowed * want.open) {
                    shadowed_device += device;
                    shadowed_march += want.shadowed;
                    shadowed_open += want.open;
                    ++shadowed;
                } else if (want.shadowed > kLit * want.open) {
                    lit_device += device;
                    lit_march += want.shadowed;
                    ++lit;
                }
            }
        }
        const double shadow_ratio = shadowed_march > 0.0 ? shadowed_device / shadowed_march : 0.0;
        const double lit_ratio = lit_march > 0.0 ? lit_device / lit_march : 0.0;
        tally->check(lit >= kLeastTexels && lit_ratio >= kLeastRatio && lit_ratio <= kMostRatio,
                     text::format("  %zu texels in the lamp's open light: the device's light %.3f x the march's", lit,
                                  lit_ratio));
        tally->check(shadowed >= kLeastTexels && shadow_ratio >= kLeastRatio && shadow_ratio <= kMostRatio &&
                         shadowed_device < kDarker * shadowed_open,
                     text::format("  %zu texels across the box's shadow: %.3f x the shadowed march's, %.3f of the "
                                  "unshadowed (a cone cut by the box)",
                                  shadowed, shadow_ratio, shadowed_open > 0.0 ? shadowed_device / shadowed_open : 0.0));
    }
    release_targets(gpu, targets);
    vk::set_rt_fog_settings({});
    rt::set_level_emitters({});
    rt::set_baked_sun({});
    rt::set_cel_world({});
    lamp_fog() = false;
}

// (added by the street air) The lamp at night in the street air: the clock's night (the moon given no light, the
// lamps on), rt_fog_air misty against clear - the light the mist adds round the lamp, the device's against the
// processor's march of the same two media. (Changed by the physical air: two weathers, the aerosol's phase.)
constexpr double kLeastAirLight = 0.02; // the street air's light summed over the texels at least (luma)

std::array<double, 2> fog_lamp_night_sums(render::Gpu& gpu, std::span<const SceneMesh> meshes,
                                          std::span<const rt::Light> points, rt::Weather air, std::size_t* texels_out,
                                          rt::StreetAir* air_out, double* processor_out)
{
    namespace vk = render::vulkan;
    vk::RtFogSettings fog;
    fog.on = true;
    fog.haze = true;
    fog.scale = 2;
    fog.weather = air;
    vk::set_rt_fog_settings(fog);
    Targets targets;
    std::array<double, 2> sums{};
    if (!make_targets(gpu, 0, &targets)) {
        return sums;
    }
    for (int frame = 0; frame < kFogFrames; ++frame) {
        draw_frame(gpu, targets, meshes, points, static_cast<uint64_t>(frame) + 1, true);
    }
    vk::RtFogTexels history;
    vk::RtFogLights lamps;
    bool read = false;
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        read = vk::read_rt_fog_image(state, {0, 0, kTargetWidth, kTargetHeight}, vk::RtFogImage::kHistory, &history);
        lamps = vk::rt_fog_lights_locked(state);
    }
    release_targets(gpu, targets);
    if (!read || lamps.lamps.size() != 1) {
        return sums;
    }
    const rt::MediumLight light = rt::medium_light();
    (void)light;
    *air_out = rt::street_air(rt::aerosol_for(air), {});
    const View view = view_from(kEye);
    *texels_out = history.texels.size();
    double processor = 0.0;
    for (uint32_t y = 0; y < history.height; ++y) {
        for (uint32_t x = 0; x < history.width; ++x) {
            const std::array<float, 4>& got = core::at(history.texels, (static_cast<std::size_t>(y) * history.width) + x);
            core::at(sums, 0) += luma_of({core::at(got, 0), core::at(got, 1), core::at(got, 2)});
            processor +=
                air_light(view, (2.0 * x) + 0.5, (2.0 * y) + 0.5, lamps.lamps.front(), lamps.scale, *air_out).shadowed;
        }
    }
    core::at(sums, 1) = processor;
    *processor_out = processor;
    return sums;
}

void run_fog_lamp_night(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    namespace vk = render::vulkan;
    text::print("the lamp in the street air at night (the clock's night, the lamps on; rt_fog_air misty against clear):\n");
    vk::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    rt::set_baked_sun(
        {.scene = 1, .found = true, .toward = {0.0F, 1.0F, 0.0F}, .confidence = 1.0F, .ground = 0.0F, .ground_known = true});
    rt::set_sun_relight({.relights = true});
    rt::DayLight day;
    day.on = true;
    day.lamps = 1.0F;
    day.moonlit = true;
    day.light = {0.0F, 0.8F, 0.6F};
    day.moon = day.light;
    day.sun = {0.0F, -0.5F, 0.866F}; // (30 degrees under the horizon: the night's air)
    day.light_colour = {0.0F, 0.0F, 0.0F}; // (no moonlight: the lamp's light alone)
    rt::set_day_light(day);
    // (round FW: lamps light the air only where the light is physical - a relit world with current data; its sun none)
    rt::set_cel_world({.relit = true, .sun = {0.0F, 0.0F, 0.0F}, .toward = {0.0F, 1.0F, 0.0F}});
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kFogLampAt),
                                            .radius = static_cast<float>(kLampReach)}}};
    std::size_t texels = 0;
    rt::StreetAir none;
    rt::StreetAir cinematic;
    double processor_without = 0.0;
    double processor_with = 0.0;
    const std::array<double, 2> without =
        fog_lamp_night_sums(gpu, meshes, points, rt::Weather::kClear, &texels, &none, &processor_without);
    const std::array<double, 2> with =
        fog_lamp_night_sums(gpu, meshes, points, rt::Weather::kMisty, &texels, &cinematic, &processor_with);
    const double device_air = core::at(with, 0) - core::at(without, 0);
    const double processor_air = processor_with - processor_without;
    const double ratio = processor_air > 0.0 ? device_air / processor_air : 0.0;
    tally->check(texels > 0 && cinematic.extinction > none.extinction && none.extinction > 0.0,
                 text::format("  the history read, the night's street air %.3g a unit at the floor (%.0f units its "
                              "height)",
                              cinematic.extinction, cinematic.height));
    tally->check(processor_air > kLeastAirLight && ratio >= kLeastRatio && ratio <= kMostRatio,
                 text::format("  the street air's light round the lamp: %.3f summed (the processor's march %.3f: x %.3f)",
                              device_air, processor_air, ratio));
    rt::set_day_light({});
    rt::set_sun_relight({});
    rt::set_baked_sun({});
    rt::set_cel_world({});
    vk::set_rt_fog_settings({});
}

// (round NK) The night air's grain: many lamps in the street air at night, the camera still - the fog's light resampled
// each frame from the list (RIS over 16 lamps, one shadow ray a step pair), so each frame's march (step 1) is noisy;
// the history (step 2) must average it as a still camera's exponential history does (NVIDIA NRD ReLAX's slow history,
// clamped to the fast history's neighbourhood, not to one noisy frame's) - its frame-to-frame noise down by the
// accumulation, its mean the march's (the clamp not eating the bright samples: no darkening). Before round NK the
// history was clamped to the noisy frame's own 3 x 3 (mean +- 1.5 deviations): the "TV static" of a dark street at
// +12 stops.
constexpr int kNoiseFrames = 32;
constexpr double kNoiseLeast = 1e-3; // a texel with at least this mean light (luma) counts

struct FogNoise {
    double noise = 0.0; // the frames' deviation over the texels' mean light (root mean square / mean)
    double mean = 0.0;  // the texels' mean light
};

FogNoise fog_noise(const std::vector<std::vector<double>>& frames)
{
    FogNoise out;
    if (frames.empty()) {
        return out;
    }
    const std::size_t texels = frames.front().size();
    double variance = 0.0;
    double mean_sum = 0.0;
    std::size_t counted = 0;
    for (std::size_t t = 0; t < texels; ++t) {
        double sum = 0.0;
        double squares = 0.0;
        for (const std::vector<double>& frame : frames) {
            sum += core::at(frame, t);
            squares += core::at(frame, t) * core::at(frame, t);
        }
        const double n = static_cast<double>(frames.size());
        const double mean = sum / n;
        if (mean < kNoiseLeast) {
            continue;
        }
        variance += std::max((squares / n) - (mean * mean), 0.0);
        mean_sum += mean;
        ++counted;
    }
    if (counted > 0 && mean_sum > 0.0) {
        out.noise = std::sqrt(variance / static_cast<double>(counted)) / (mean_sum / static_cast<double>(counted));
        out.mean = mean_sum / static_cast<double>(counted);
    }
    return out;
}

void run_fog_noise(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    namespace vk = render::vulkan;
    text::print("the night air's grain (16 lamps in the misty street air, the camera still):\n");
    vk::set_rt_light_settings(settings_for(true, 4));
    rt::set_level_emitters({});
    rt::set_baked_sun(
        {.scene = 1, .found = true, .toward = {0.0F, 1.0F, 0.0F}, .confidence = 1.0F, .ground = 0.0F, .ground_known = true});
    rt::set_sun_relight({.relights = true});
    rt::DayLight day;
    day.on = true;
    day.lamps = 1.0F;
    day.moonlit = true;
    day.light = {0.0F, 0.8F, 0.6F};
    day.moon = day.light;
    day.sun = {0.0F, -0.5F, 0.866F};
    day.light_colour = {0.0F, 0.0F, 0.0F};
    rt::set_day_light(day);
    // (round FW: lamps light the air only where the light is physical - a relit world with current data; its sun none)
    rt::set_cel_world({.relit = true, .sun = {0.0F, 0.0F, 0.0F}, .toward = {0.0F, 1.0F, 0.0F}});
    vk::RtFogSettings fog;
    fog.on = true;
    fog.haze = true;
    fog.scale = 2;
    fog.weather = rt::Weather::kMisty;
    vk::set_rt_fog_settings(fog);
    // 16 lamps round the box, some behind it (their air shadowed), of different colours and strengths
    std::vector<rt::Light> points;
    constexpr int kSide = 4;
    for (int i = 0; i < kSide * kSide; ++i) {
        const double x = -90.0 + (60.0 * static_cast<double>(i % kSide));
        const double z = -90.0 + (60.0 * static_cast<double>(i / kSide));
        const float strength = 0.25F + (0.25F * static_cast<float>(i % 3));
        points.push_back({.kind = rt::Light::Kind::kPoint,
                          .colour = {strength, 0.9F * strength, 0.7F * strength},
                          .position = floats({x, 15.0 + (10.0 * static_cast<double>(i % 2)), z}),
                          .radius = static_cast<float>(kLampReach) * 0.5F});
    }
    Targets targets;
    const bool made = make_targets(gpu, 0, &targets);
    std::vector<std::vector<double>> raw;
    std::vector<std::vector<double>> history;
    bool read = made;
    for (int frame = 0; read && frame < kFogFrames + kNoiseFrames; ++frame) {
        draw_frame(gpu, targets, meshes, points, static_cast<uint64_t>(frame) + 1, true);
        if (frame < kFogFrames) {
            continue;
        }
        vk::RtFogTexels raw_texels;
        vk::RtFogTexels history_texels;
        {
            vk::Backend& state = vk::backend();
            const std::scoped_lock lock(state.mutex);
            read = vk::read_rt_fog_image(state, {0, 0, kTargetWidth, kTargetHeight}, vk::RtFogImage::kRaw, &raw_texels) &&
                   vk::read_rt_fog_image(state, {0, 0, kTargetWidth, kTargetHeight}, vk::RtFogImage::kHistory,
                                         &history_texels);
        }
        const auto lumas = [](const vk::RtFogTexels& texels) {
            std::vector<double> out;
            out.reserve(texels.texels.size());
            for (const std::array<float, 4>& t : texels.texels) {
                out.push_back(luma_of({core::at(t, 0), core::at(t, 1), core::at(t, 2)}));
            }
            return out;
        };
        raw.push_back(lumas(raw_texels));
        history.push_back(lumas(history_texels));
    }
    release_targets(gpu, targets);
    const FogNoise kept = fog_noise(history);
    // (round FOG - the froxels: several samples a froxel a frame and its reprojected history; before, each pixel's march
    // took one resampled light a step pair and a ReLAX-style history: 0.072 of its light here, far more in the game's
    // dark street - round-nk.md, round-fog.md)
    constexpr double kMostFogGrain = 0.02;
    tally->check(read && kept.mean > 0.0 && kept.noise <= kMostFogGrain,
                 text::format("  the frames' grain: the fog's light deviates %.4f of itself frame to frame (at most "
                              "%.2f; its mean %.4g)",
                              kept.noise, kMostFogGrain, kept.mean));
    rt::set_day_light({});
    rt::set_sun_relight({});
    rt::set_baked_sun({});
    rt::set_cel_world({});
    vk::set_rt_fog_settings({});
}

// (added for the washed-out streets) Many lamps over the floor - 49 bright point lights in a 7 x 7 grid 40 units up, as a
// lamp-lit street packs them: the pass as the processor's (the sum held under the knee), the knee reached (their raw sum
// past it), and no floor pixel burnt white - before, their summed light at the default strength washed it out.
// (round LD2: the light energy audit's "each light counted once on the relit world" case deleted with the light
// stream it read; its sun and the floor's pixels serve the per-surface cases below)
constexpr std::array<double, 3> kStreamSun{1.0, 0.75, 0.4}; // (toward the sun - normalised below)
// The floor's pixels well inside the sun's light or the box's shadow (no edge within kClearCut + 1 pixels): their
// drawn colour and whether they are shadowed.
struct FloorPixel {
    int x = 0;
    int y = 0;
    bool shadowed = false;
};
std::vector<FloorPixel> floor_pixels(const Vec3& toward)
{
    const View view = view_from(kEye);
    std::vector<int> state(static_cast<std::size_t>(kColumns) * kRows, -1); // -1 not floor, 0 lit, 1 shadowed
    for (int y = 0; y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            const Seen seen = seen_at(view, x, y);
            if (seen.solid != 1 || y_of(seen.normal) < 0.5) {
                continue;
            }
            const Hit hit = intersect(core::at(kScene, 1), step(seen.point, seen.normal, 1.0), toward);
            core::at(state, (static_cast<std::size_t>(y) * kColumns) + static_cast<std::size_t>(x)) =
                hit.distance < kNoHit ? 1 : 0;
        }
    }
    std::vector<FloorPixel> out;
    constexpr int kMargin = kClearCut + 1;
    for (int y = kMargin; y < kRows - kMargin; ++y) {
        for (int x = kMargin; x < kColumns - kMargin; ++x) {
            const int here = core::at(state, (static_cast<std::size_t>(y) * kColumns) + static_cast<std::size_t>(x));
            bool clear = here >= 0;
            for (int dy = -kMargin; dy <= kMargin && clear; ++dy) {
                for (int dx = -kMargin; dx <= kMargin && clear; ++dx) {
                    clear = core::at(state, (static_cast<std::size_t>(y + dy) * kColumns) +
                                                static_cast<std::size_t>(x + dx)) == here;
                }
            }
            if (clear) {
                out.push_back({.x = x, .y = y, .shadowed = here == 1});
            }
        }
    }
    return out;
}

// The floor's clear-cut pixels against their expected colour: the drawn colour x `lit` where the sun reaches, x
// `shadowed` in the box's shadow (each held to [0, 1]). Counts the pixels of each and the wrong ones.
struct FloorCompared {
    int lit = 0;
    int shadowed = 0;
    int wrong = 0;
    double worst = 0.0;
};
FloorCompared compare_floor(const std::vector<uint8_t>& texels, std::span<const FloorPixel> pixels, double lit,
                            double shadowed)
{
    FloorCompared out;
    const Rgb drawn = drawn_colour(core::at(kScene, 0).drawn);
    for (const FloorPixel& pixel : pixels) {
        const Rgb got = pixel_at(texels, pixel.x, pixel.y);
        const double factor = pixel.shadowed ? shadowed : lit;
        bool bad = false;
        for (std::size_t c = 0; c < 3; ++c) {
            // (lighting round A2: the light store holds linear light - its factor is linear as it is; the check's 8-bit
            // target holds a multiplying factor to 1 - brightening needs the float frame)
            const double want = std::clamp(core::at(drawn, c) * std::min(factor, 1.0), 0.0, 1.0);
            const double error = std::abs(core::at(got, c) - want) * kByteRange;
            out.worst = std::max(out.worst, error);
            bad = bad || error > kTolerance;
        }
        out.wrong += bad ? 1 : 0;
        out.lit += pixel.shadowed ? 0 : 1;
        out.shadowed += pixel.shadowed ? 1 : 0;
    }
    return out;
}

// --- (round V) the world lit per surface: the inputs read by the surfaces' own shading -------------------------------
// gpu_vulkan/vulkan_surface_light.h: in a view of a relit level (rt::cel_world().relit) drawn into the linear frame, the
// world's draws are kept, their depth drawn first, the sun's visibility made from it, then the draws shaded with it.
// The floor drawn here with a blended first pass (alpha 1, depth written - New Jersey's roads), unlit: its colour lit
// already takes the inputs by shares (kLightShare: the direct light's share x the visibility + the rest). Checked:
//   - order: the floor drawn before the box and after it give the same picture, and the box's shadow on the floor
//     either way (the floor's own light x (1 - the direct share) in the shadow, x 1 in the sun) - before round V the
//     pass multiplied what was drawn before it, and a floor drawn after it had no shadow;
//   - glass (blended by its alpha, no depth written, 60 units over the floor) over the shadow: its own colour is not
//     darkened - the pixel is half the glass's light and half the shadowed floor's;
//   - a glow (added) over the shadow: its light added whole.
// The check reads the float frame (linear light) before the tone mapping.
constexpr double kShareDirect = 0.5;  // the lighting state's direct share made here
constexpr double kOverFloor = 60.0;   // the glass's and the glow's height
constexpr uint32_t kGlassColour = 0x8060A0E0; // (alpha 0.5)
constexpr uint32_t kGlowColour = 0xFF302010;
constexpr double kLinearTolerance = 0.004; // (half floats near 0.01 - 0.3: a few steps)

double half_to_double(uint16_t half)
{
    constexpr int kBias = 15;
    constexpr uint32_t kMantissa = 0x3FFU;
    const uint32_t exponent = (static_cast<uint32_t>(half) >> 10U) & 0x1FU;
    const uint32_t mantissa = static_cast<uint32_t>(half) & kMantissa;
    double value = exponent == 0 ? std::ldexp(static_cast<double>(mantissa), -24)
                                 : std::ldexp(static_cast<double>(mantissa | 0x400U), static_cast<int>(exponent) - kBias - 10);
    return (half & 0x8000U) != 0 ? -value : value;
}

Rgb linear_pixel_at(const std::vector<uint8_t>& texels, int x, int y)
{
    constexpr std::size_t kHalfPixelBytes = 8;
    const std::size_t at = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * kHalfPixelBytes;
    Rgb out{};
    for (std::size_t c = 0; c < 3; ++c) {
        const auto half = static_cast<uint16_t>(core::at(texels, at + (2 * c)) | (core::at(texels, at + (2 * c) + 1) << 8U));
        core::at(out, c) = half_to_double(half);
    }
    return out;
}

// (round SHEETS) the alpha channel of an RGBA16F image's pixel
double half_alpha_at(const std::vector<uint8_t>& texels, int x, int y)
{
    constexpr std::size_t kHalfPixelBytes = 8;
    const std::size_t at = (((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * kHalfPixelBytes) + 6;
    return half_to_double(static_cast<uint16_t>(core::at(texels, at) | (core::at(texels, at + 1) << 8U)));
}

Rgb linear_of(uint32_t argb)
{
    const Rgb display = drawn_colour(argb);
    return {rt::linear_from_display(core::at(display, 0)), rt::linear_from_display(core::at(display, 1)),
            rt::linear_from_display(core::at(display, 2))};
}

// A horizontal quad at `height` over x in [x0, x1], z in [z0, z1] (two triangles).
std::vector<ColourVertex> quad_at(double height, double x0, double x1, double z0, double z1, uint32_t colour)
{
    const auto f = [](double v) { return static_cast<float>(v); };
    const std::array<std::array<float, 3>, 4> corners{{{f(x0), f(height), f(z0)},
                                                       {f(x1), f(height), f(z0)},
                                                       {f(x1), f(height), f(z1)},
                                                       {f(x0), f(height), f(z1)}}};
    std::vector<ColourVertex> out;
    for (const std::size_t i : {0U, 1U, 2U, 0U, 2U, 3U}) {
        out.push_back({.position = core::at(corners, i), .colour = colour});
    }
    return out;
}

// Whether the eye's ray through the pixel crosses the quad at `height` over x in [x0, x1], z in [z0, z1].
bool through_quad(int x, int y, double height, double x0, double x1, double z0, double z1)
{
    const View view = view_from(kEye);
    const double ndc_x = (2.0 * (x + 0.5) / kTargetWidth) - 1.0;
    const double ndc_y = 1.0 - (2.0 * (y + 0.5) / kTargetHeight);
    const Vec3 direction = normalised(
        step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height), view.back, -1.0));
    if (y_of(direction) >= 0.0) {
        return false;
    }
    const double t = (height - y_of(kEye)) / y_of(direction);
    const Vec3 at = step(kEye, direction, t);
    return x_of(at) > x0 + 2.0 && x_of(at) < x1 - 2.0 && z_of(at) > z0 + 2.0 && z_of(at) < z1 - 2.0;
}

// (round LAYER) A standing quad at z = `z` over x in [x0, x1], y in [y0, y1], facing +z (two triangles).
std::vector<ColourVertex> standing_quad_at(double z, double x0, double x1, double y0, double y1, uint32_t colour)
{
    const auto f = [](double v) { return static_cast<float>(v); };
    const std::array<std::array<float, 3>, 4> corners{
        {{f(x0), f(y0), f(z)}, {f(x1), f(y0), f(z)}, {f(x1), f(y1), f(z)}, {f(x0), f(y1), f(z)}}};
    std::vector<ColourVertex> out;
    for (const std::size_t i : {0U, 1U, 2U, 0U, 2U, 3U}) {
        out.push_back({.position = core::at(corners, i), .colour = colour});
    }
    return out;
}

// (round LAYER) Where the eye's ray through the pixel crosses the plane z = `z` (false: it doesn't, going away from it).
bool standing_point(int x, int y, double z, Vec3* at)
{
    const View view = view_from(kEye);
    const double ndc_x = (2.0 * (x + 0.5) / kTargetWidth) - 1.0;
    const double ndc_y = 1.0 - (2.0 * (y + 0.5) / kTargetHeight);
    const Vec3 direction = normalised(
        step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height), view.back, -1.0));
    if (z_of(direction) >= 0.0) {
        return false;
    }
    *at = step(kEye, direction, (z - z_of(kEye)) / z_of(direction));
    return true;
}

// (round SKIN) kCover*: a quad alpha-blended over the floor that WRITES depth (a character's laces, a fence's soft edge -
// engine/gfx/rt_coverage.h), its vertex alpha kCoverColour's at three heights
// (round SKIN2) kLitPane: a lit object's see-through pane (alpha-blended, no depth written, wholly opaque by its alpha -
// its pixels its own light) kPaneHeight over the floor beside the box, on the side away from the sun - the box's sun
// shadow falls across part of it; lit by the one light (linear: its key the sun, nothing else)
// (round EQUAL) kUnkept: before the floor and the box, an opaque quad kOverFloor over half the floor drawn as it comes
// (the world's surfaces not being drawn - not kept) into the view's depth, writing it: the prepass's depth is then not
// the kept draws' alone (the cleared-depth replay draws the floor over that quad; over the laid depth it would show the
// quad); kWrittenGlowBetween / kWrittenGlowLast: an added glow kOverFloor over half the floor that writes depth (kept,
// not prepassed) drawn between the floor and the box / after both (draw_per_surface's written_glow)
enum class Over : uint8_t {
    kNothing,
    kGlass,
    kGlow,
    kLitGlow,
    kCoverFull,
    kCoverHigh,
    kCoverLow,
    kCoverLowThrough, // (round RR2) kCoverLow's quad drawn as a see-through surface (no depth written)
    kLitPane,
    // (round RR2 - engine/gfx/rt_coverage.h) kLitPane's pane at alpha 0.75 / 0.25, see-through (kLitPaneHigh / Low) and
    // writing depth (kLitCoverHigh / Low: an alpha-blended surface that writes depth, lit by the light model)
    kLitPaneHigh,
    kLitPaneLow,
    kLitCoverWhole, // (its alpha the whole: an opaque surface drawn blended)
    kLitCoverHigh,
    kLitCoverLow,
    kLitCoverEdge, // (round RR2) the cover with a soft edge: whole up to kEdgeFrom, down to nothing over edge_width()
    kLitCoverTwo,  // (round RR5) kLitCoverLow's pane as two draws, a triangle each: two second emissions in one view
    kTiles,
    kTilesAgain,
    kUnkept,
    kWrittenGlowBetween,
    kWrittenGlowLast
};
// (round CPU2) kTiles: kTileSide x kTileSide opaque tiles over the floor, each a little larger than its cell - its
// neighbours overlapping it in the same plane, so the last drawn shows: the picture depends on the draws' order
// (round PERSIST) kTilesAgain: the tiles, then the same tiles again as they come (the world's surfaces no longer being
// drawn - not kept, not lit per surface; the view's light state otherwise the same): one block in two roles
constexpr int kTileSide = 16;
constexpr double kTileCell = 15.0;
constexpr double kTileOverlap = 1.6;
constexpr double kPaneHeight = 10.0;
constexpr std::array<double, 4> kPane{-100.0, -14.0, -60.0, 60.0}; // x0, x1, z0, z1
// (round RR2 - ff_shaders.cpp light_find_beside) kLitCoverEdge's soft edge: the pane whole from its x0 to kEdgeFrom, its
// alpha falling to nothing over edge_width() (the case sets it: ten pixels of the picture)
constexpr double kEdgeFrom = -60.0;
double& edge_width()
{
    static double width = 12.0;
    return width;
}
constexpr uint32_t kCoverColour = 0x00C08040U; // (rgb; the alpha per case: 0xFF, 0xC0 - 0.75 -, 0x40 - 0.25)

// (round RG) A lit glow - an added quad drawn with the fixed-function light, normals and coordinates (a lit object's draw: lit per
// pixel in such a view), kLitGlowOver over the floor: well within the 1 % of its distance at which a fragment counts as
// the surface the inputs were made for.
constexpr double kLitGlowOver = 0.5;
struct NormalVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    uint32_t colour = 0;
    std::array<float, 2> uv{};
};
constexpr uint32_t kFvfColourNormal = 0x152; // XYZ | NORMAL | DIFFUSE | TEX1 (stage 0's coordinates: lit per pixel)
// Its program the game's single-texture material shader (texture x vertex colour x 4 - one the per-pixel lighting
// takes), its texture white.
constexpr std::string_view kLitGlowShader = "ps.1.1\ntex t0\nmul r0.rgb,t0,c0\n+mul_x2 r0.a,v0.a,t0.a\nmul_x4 r0.rgb,v0,r0\n";
struct LitGlowDraw {
    render::GpuTexture* texture = nullptr;
    render::GpuPixelShader* shader = nullptr;
    render::GpuPixelShader* untextured = nullptr; // (round VEIL: the untextured program - vertex colour x pass colour x 2)
};
constexpr std::string_view kUntexturedShader = "ps.1.1\nmul_x2 r0.rgb,v0,c0\n+mov r0.a, v0.a\n";
LitGlowDraw& lit_glow_draw()
{
    static LitGlowDraw draw;
    return draw;
}

// A mark over the whole view, laid between the inputs and the shading: (round DB) the decals' layers (the deferred decal's DBuffer - vulkan_surface_light.h) set to
// `albedo` (albedo x a + rgb) and `layer` (roughness x a + r, F0 x a + g). The default: a darkening by kMark (no colour
// of its own, the material's roughness and F0 kept - a wet patch's kind).
constexpr float kMark = 0.5F;
class MarkListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kSurfaceShading - 2; }
    void opaque_drawn(const rt::ViewDrawn& /*view*/) override
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        const render::vulkan::SurfaceInputs* const inputs = render::vulkan::surface_inputs(state);
        if (inputs == nullptr || inputs->decals == nullptr || inputs->layer == nullptr) {
            return;
        }
        VkCommandBuffer commands = render::vulkan::outside_pass(state);
        const VkImageSubresourceRange all{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1};
        for (const auto& [image, value] : {std::pair{inputs->decals, albedo}, std::pair{inputs->layer, layer},
                                           std::pair{inputs->lamps, lamps}}) {
            if (image == inputs->lamps && std::get<3>(lamps) < 0.0F) {
                continue; // (the lamps input left as the passes wrote it)
            }
            render::vulkan::Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
            const VkClearColorValue clear{.float32 = {core::at(value, 0), core::at(value, 1), core::at(value, 2), core::at(value, 3)}};
            vkCmdClearColorImage(commands, image->image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &all);
            render::vulkan::Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
        }
        state.bound = render::vulkan::BoundState{};
        ++marked;
    }
    std::array<float, 4> albedo{0.0F, 0.0F, 0.0F, kMark};
    std::array<float, 4> layer{0.0F, 0.0F, 0.0F, 1.0F};
    // (round BIAS) the lamps input (a white diffuser's light: ReSTIR DI's, the lamps pass's) set too, unless w < 0
    std::array<float, 4> lamps{0.0F, 0.0F, 0.0F, -1.0F};
    int marked = 0;
};

// (round CENSUS) `textured_floor` non-zero: the floor drawn as an unlit surface without a light store - its own colours
// (this vertex colour), stage 0's white texture through the lit glow's material program (lit_glow_draw; its pass colour
// kNoStorePass), opaque - as the game draws an unlit prop or a world mesh the relit data has no entry for.
constexpr float kNoStorePass = 0.25F; // (c0: the material's colour - x 4 with the neutral v0 0.5: display 0.5)
struct TexturedVertex {
    std::array<float, 3> position{};
    uint32_t colour = 0;
    std::array<float, 2> uv{};
};
constexpr uint32_t kFvfColourTexture = 0x142; // XYZ | DIFFUSE | TEX1

// (round LD2b) The light passes' histories and random sequences started again (vulkan_rt_scene.h
// restart_light_sequence_locked): the frame drawn next is lit as at a fresh start - ReSTIR DI's and GI's first frame,
// their sequences from their start, the radiance cache empty - so two frames of one scene, each drawn after it, are the
// same to the bit (the per-surface cases compare frames drawn in other orders, with other draws over the surface, or
// recorded in other ways). Before round LD2b their light was the passes tier's - deterministic, no history.
bool& restart_before_frame()
{
    static bool restart = true;
    return restart;
}
void restart_light()
{
    if (!restart_before_frame()) {
        return;
    }
    render::vulkan::Backend& state = render::vulkan::backend();
    const std::scoped_lock lock(state.mutex);
    render::vulkan::restart_light_sequence_locked(state);
}

// (round LD2b) The light inputs a frame's surfaces were shaded with, read back (RGBA16F each, the target's size; empty
// where the view had none): layer 0's - the visibility (the sun's traced visibility, -1 not traced; the direct share; the
// indirect light's visibility, 0 where ReSTIR GI lit the pixel), the lamps input (a white diffuser's light: ReSTIR DI's
// lamps and GI's diffuse), the lamps on the traced albedo, the specular input (GI's specular light over E) - and layer 1's
// (the front layer: its light, its disc's light and visibility, its specular). What the per-surface cases' expected
// pictures are worked out from: the light model on the surface's material with these inputs.
struct InputsRead {
    std::vector<uint8_t> visibility;
    std::vector<uint8_t> lamps;
    std::vector<uint8_t> lamps_on;
    std::vector<uint8_t> specular;
    std::vector<uint8_t> front_light;
    std::vector<uint8_t> front_sun;
    std::vector<uint8_t> front_specular;
};
// Set by a case before drawing a frame whose inputs it wants (draw_per_surface / draw_layers read them into it).
InputsRead*& inputs_wanted()
{
    static InputsRead* wanted = nullptr;
    return wanted;
}
// Read into inputs_wanted() (nothing where it is null): after the frame's shading, before its colour is read.
bool read_inputs()
{
    InputsRead* const out = inputs_wanted();
    if (out == nullptr) {
        return true;
    }
    render::vulkan::Backend& state = render::vulkan::backend();
    const std::scoped_lock lock(state.mutex);
    const render::vulkan::SurfaceInputs inputs = render::vulkan::surface_input_images(state);
    render::vulkan::FrontLayerImages front;
    const bool front_made = render::vulkan::surface_light_front_images(&front);
    if (!render::vulkan::finish_work(state)) {
        return false;
    }
    const std::size_t bytes = static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8;
    bool read = true;
    const auto take = [&](render::vulkan::Image* image, std::vector<uint8_t>* into) {
        into->clear();
        if (image != nullptr && read) {
            into->resize(bytes);
            read = state.memory.read_image_level(image, 0, into);
        }
    };
    take(inputs.visibility, &out->visibility);
    take(inputs.lamps, &out->lamps);
    take(inputs.lamps_on, &out->lamps_on);
    take(inputs.specular, &out->specular);
    take(front_made ? front.light : nullptr, &out->front_light);
    take(front_made ? core::at(front.sun, 0) : nullptr, &out->front_sun);
    take(front_made ? front.specular : nullptr, &out->front_specular);
    return read;
}
// An RGBA16F image's pixel (all four channels; zeros where the image wasn't read).
std::array<double, 4> rgba_at(const std::vector<uint8_t>& texels, int x, int y)
{
    std::array<double, 4> out{};
    const std::size_t at = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * 8;
    if (at + 8 > texels.size()) {
        return out;
    }
    for (std::size_t c = 0; c < out.size(); ++c) {
        core::at(out, c) =
            half_to_double(static_cast<uint16_t>(core::at(texels, at + (2 * c)) | (core::at(texels, at + (2 * c) + 1) << 8U)));
    }
    return out;
}

// A frame of the view lit per surface: the floor (blended first pass) before or after the box, and what is over it.
bool draw_per_surface(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes, bool floor_first,
                      Over over, uint64_t frame, std::vector<uint8_t>* texels, std::vector<uint8_t>* guides = nullptr,
                      std::vector<uint8_t>* layer = nullptr, uint32_t textured_floor = 0, bool untextured_floor = false,
                      const Vec3* pane_sun = nullptr)
{
    using render::GpuRenderState;
    restart_light(); // (round LD2b)
    rt::FrameRecord& record = rt::frame_record();
    record = rt::FrameRecord{};
    record.frame = frame;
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
    gpu.set_viewport({.x = 0, .y = 0, .width = kTargetWidth, .height = kTargetHeight, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, 0xFF000000U, 1.0F, 0);
    rt::view_begins(view_drawn());
    rt::set_world_surfaces_drawing(true);
    draw_scene(gpu, {}); // (the states and the camera)
    const auto draw_solid = [&gpu](const Solid& solid, bool blended) {
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, blended ? 1U : 0U);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendSrcAlpha);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendInvSrcAlpha);
        std::vector<ColourVertex> vertices;
        for (const std::array<float, 3>& position : triangles_of(solid)) {
            vertices.push_back({.position = position, .colour = solid.drawn});
        }
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(vertices.size() / 3),
                             vertices.data(), sizeof(ColourVertex));
    };
    const auto draw_floor = [&gpu, &draw_solid, textured_floor, untextured_floor] {
        if (textured_floor == 0) {
            draw_solid(core::at(kScene, 0), true);
            return;
        }
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
        if (untextured_floor) {
            // (round VEIL) the untextured program: its colour the vertex colour x the pass colour x 2 - under the neutral
            // v0 0.5 the pass colour, here 2 x kNoStorePass: the textured floor's albedo
            gpu.set_pixel_shader(lit_glow_draw().untextured);
            constexpr std::array<float, 4> kPass{2.0F * kNoStorePass, 2.0F * kNoStorePass, 2.0F * kNoStorePass, 0.5F};
            gpu.set_pixel_constants(0, kPass.data(), 1);
            const std::vector<ColourVertex> quad = quad_at(0.0, -kFloorHalf, kFloorHalf, -kFloorHalf, kFloorHalf, textured_floor);
            gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                                 sizeof(ColourVertex));
            gpu.set_pixel_shader(nullptr);
            return;
        }
        gpu.set_vertex_format(kFvfColourTexture);
        gpu.set_texture(0, lit_glow_draw().texture);
        gpu.set_pixel_shader(lit_glow_draw().shader);
        constexpr std::array<float, 4> kPass{kNoStorePass, kNoStorePass, kNoStorePass, 0.5F};
        gpu.set_pixel_constants(0, kPass.data(), 1);
        std::vector<TexturedVertex> quad;
        for (const ColourVertex& corner : quad_at(0.0, -kFloorHalf, kFloorHalf, -kFloorHalf, kFloorHalf, textured_floor)) {
            quad.push_back({.position = corner.position, .colour = corner.colour});
        }
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                             sizeof(TexturedVertex));
        gpu.set_pixel_shader(nullptr);
        gpu.set_texture(0, nullptr);
        gpu.set_vertex_format(kFvfColour);
    };
    if (over == Over::kUnkept) {
        rt::set_world_surfaces_drawing(false);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
        const std::vector<ColourVertex> quad = quad_at(kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf, kGlassColour);
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                             sizeof(ColourVertex));
        rt::set_world_surfaces_drawing(true);
    }
    // (round EQUAL) a glow added over half the floor writing depth - kept, never prepassed (it adds): after the floor
    // and before the box (kWrittenGlowBetween), or after both (kWrittenGlowLast)
    const auto written_glow = [&gpu] {
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendOne);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendOne);
        const std::vector<ColourVertex> quad = quad_at(kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf, kGlowColour);
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                             sizeof(ColourVertex));
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    };
    if (floor_first) {
        draw_floor();
        if (over == Over::kWrittenGlowBetween) {
            written_glow();
        }
        draw_solid(core::at(kScene, 1), false);
    } else {
        draw_solid(core::at(kScene, 1), false);
        draw_floor();
    }
    if (over == Over::kWrittenGlowLast) {
        written_glow();
    }
    if (over == Over::kLitGlow) {
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 0);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendOne);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendOne);
        gpu.set_render_state(GpuRenderState::kLighting, 1);
        gpu.set_render_state(GpuRenderState::kDiffuseMaterialSource, value::kSourceColour1);
        gpu.set_material({.diffuse = {1, 1, 1, 1}, .ambient = {}, .specular = {}, .emissive = {}, .power = 0});
        render::GpuLight light{};
        light.type = value::kLightDirectional;
        light.diffuse = {1, 1, 1, 1};
        light.direction = {0.0F, -1.0F, 0.0F};
        gpu.set_light(0, light);
        gpu.enable_light(0, true);
        gpu.set_vertex_format(kFvfColourNormal);
        gpu.set_texture(0, lit_glow_draw().texture);
        gpu.set_pixel_shader(lit_glow_draw().shader);
        constexpr std::array<float, 4> kWhite{0.5F, 0.5F, 0.5F, 0.5F}; // (c0: the pass colour, x 4 with v0 - the texel)
        gpu.set_pixel_constants(0, kWhite.data(), 1);
        std::vector<NormalVertex> quad;
        for (const ColourVertex& corner : quad_at(kLitGlowOver, -kFloorHalf, 0.0, 0.0, kFloorHalf, kGlowColour)) {
            quad.push_back({.position = corner.position, .normal = {0.0F, 1.0F, 0.0F}, .colour = corner.colour});
        }
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                             sizeof(NormalVertex));
        gpu.set_pixel_shader(nullptr);
        gpu.set_texture(0, nullptr);
        gpu.enable_light(0, false);
        gpu.set_render_state(GpuRenderState::kLighting, 0);
        gpu.set_vertex_format(kFvfColour);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    } else if (over == Over::kLitPane || over == Over::kLitPaneHigh || over == Over::kLitPaneLow ||
               over == Over::kLitCoverWhole || over == Over::kLitCoverHigh || over == Over::kLitCoverLow ||
               over == Over::kLitCoverEdge || over == Over::kLitCoverTwo) {
        // (round SKIN2) the one light (render_pc's OneLightSent: linear light) - its key the sun alone
        // (round RR2) its vertex alpha (0x80 the whole): 0x60 - 0.75 -, 0x20 - 0.25; the covers write depth
        const bool covers = over == Over::kLitCoverWhole || over == Over::kLitCoverHigh || over == Over::kLitCoverLow ||
                            over == Over::kLitCoverEdge || over == Over::kLitCoverTwo;
        const uint32_t pane_alpha = over == Over::kLitPane || over == Over::kLitCoverWhole || over == Over::kLitCoverEdge
                                        ? 0x80U
                                    : (over == Over::kLitPaneHigh || over == Over::kLitCoverHigh ? 0x60U : 0x20U);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, covers ? 1 : 0);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendSrcAlpha);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendInvSrcAlpha);
        gpu.set_render_state(GpuRenderState::kLighting, 1);
        gpu.set_render_state(GpuRenderState::kLinearLights, 1);
        gpu.set_render_state(GpuRenderState::kAmbient, 0x00000000U);
        gpu.set_render_state(GpuRenderState::kDiffuseMaterialSource, value::kSourceColour1);
        gpu.set_material({.diffuse = {1, 1, 1, 1}, .ambient = {}, .specular = {}, .emissive = {}, .power = 0});
        // (round DEPTH: `pane_sun` in its place when given - the low sun's case)
        const Vec3 toward = pane_sun != nullptr
                                ? *pane_sun
                                : normalised({core::at(kStreamSun, 0), core::at(kStreamSun, 1), core::at(kStreamSun, 2)});
        render::GpuLight light{};
        light.type = value::kLightDirectional;
        light.diffuse = {1, 1, 1, 1};
        light.direction = {static_cast<float>(-x_of(toward)), static_cast<float>(-y_of(toward)), static_cast<float>(-z_of(toward))};
        gpu.set_light(0, light);
        gpu.enable_light(0, true);
        gpu.set_vertex_format(kFvfColourNormal);
        gpu.set_texture(0, lit_glow_draw().texture);
        gpu.set_pixel_shader(lit_glow_draw().shader);
        constexpr std::array<float, 4> kWhite{0.5F, 0.5F, 0.5F, 0.5F};
        gpu.set_pixel_constants(0, kWhite.data(), 1);
        std::vector<NormalVertex> quad;
        // (round RR2: the soft edge's pane ends at kEdgeFrom, whole)
        const double pane_ends = over == Over::kLitCoverEdge ? kEdgeFrom : core::at(kPane, 1);
        for (const ColourVertex& corner : quad_at(kPaneHeight, core::at(kPane, 0), pane_ends, core::at(kPane, 2),
                                                  core::at(kPane, 3), (pane_alpha << 24U) | 0x00FFFFFFU)) {
            quad.push_back({.position = corner.position, .normal = {0.0F, 1.0F, 0.0F}, .colour = corner.colour});
        }
        if (over == Over::kLitCoverEdge) {
            // ... and its edge: the alpha from the whole at kEdgeFrom to nothing edge_width() on (quad_at's corners:
            // x0 z0, x1 z0, x1 z1, x0 z0, x1 z1, x0 z1)
            constexpr std::array<bool, 6> kFar{false, true, true, false, true, false};
            std::size_t corner_index = 0;
            for (const ColourVertex& corner : quad_at(kPaneHeight, kEdgeFrom, kEdgeFrom + edge_width(), core::at(kPane, 2),
                                                      core::at(kPane, 3), 0x80FFFFFFU)) {
                quad.push_back({.position = corner.position,
                                .normal = {0.0F, 1.0F, 0.0F},
                                .colour = core::at(kFar, corner_index++) ? 0x00FFFFFFU : corner.colour});
            }
        }
        if (over == Over::kLitCoverTwo) {
            // (round RR5) a draw a triangle: each with its kept part and its part a half or under
            gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 1, quad.data(), sizeof(NormalVertex));
            gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 1, &core::at(quad, 3), sizeof(NormalVertex));
        } else {
            gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                                 sizeof(NormalVertex));
        }
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
        gpu.set_pixel_shader(nullptr);
        gpu.set_texture(0, nullptr);
        gpu.enable_light(0, false);
        gpu.set_render_state(GpuRenderState::kLinearLights, 0);
        gpu.set_render_state(GpuRenderState::kLighting, 0);
        gpu.set_vertex_format(kFvfColour);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    } else if (over == Over::kCoverFull || over == Over::kCoverHigh || over == Over::kCoverLow ||
               over == Over::kCoverLowThrough) {
        // (round SKIN) blended by its alpha, its depth written - as the game draws such a surface
        const uint32_t alpha = over == Over::kCoverFull ? 0xFFU : (over == Over::kCoverHigh ? 0xC0U : 0x40U);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, over == Over::kCoverLowThrough ? 0 : 1);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendSrcAlpha);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendInvSrcAlpha);
        const std::vector<ColourVertex> quad =
            quad_at(kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf, (alpha << 24U) | kCoverColour);
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                             sizeof(ColourVertex));
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
    } else if (over == Over::kTiles || over == Over::kTilesAgain) {
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
        for (int pass = 0; pass < (over == Over::kTilesAgain ? 2 : 1); ++pass) {
            if (pass == 1) {
                rt::set_world_surfaces_drawing(false); // (round PERSIST: drawn as they come)
            }
            for (int i = 0; i < kTileSide * kTileSide; ++i) {
                const double x0 = (static_cast<double>(i % kTileSide) - (kTileSide / 2)) * kTileCell;
                const double z0 = (static_cast<double>(i / kTileSide) - (kTileSide / 2)) * kTileCell;
                const auto index = static_cast<uint32_t>(i);
                const uint32_t colour = 0xFF000000U | ((index * 0x9E3779B1U) >> 8U);
                const std::vector<ColourVertex> quad =
                    quad_at(kOverFloor, x0, x0 + (kTileCell * kTileOverlap), z0, z0 + (kTileCell * kTileOverlap), colour);
                gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3),
                                     quad.data(), sizeof(ColourVertex));
            }
        }
    } else if (over != Over::kNothing && over != Over::kUnkept && over != Over::kWrittenGlowBetween &&
               over != Over::kWrittenGlowLast) {
        const bool glass = over == Over::kGlass;
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 0);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, glass ? value::kBlendSrcAlpha : value::kBlendOne);
        gpu.set_render_state(GpuRenderState::kDestBlend, glass ? value::kBlendInvSrcAlpha : value::kBlendOne);
        const std::vector<ColourVertex> quad =
            quad_at(kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf, glass ? kGlassColour : kGlowColour);
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(quad.size() / 3), quad.data(),
                             sizeof(ColourVertex));
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    }
    rt::set_world_surfaces_drawing(false);
    rt::opaque_view_drawn(view_drawn());
    bool read = true;
    if (guides != nullptr) { // (Ray Reconstruction's guides as the surfaces wrote them)
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::Image* const image = render::vulkan::surface_light_guides(state);
        guides->resize(static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 16); // (RGBA32UI)
        const bool finished = image != nullptr && render::vulkan::finish_work(state);
        const bool copied = finished && state.memory.read_image_level(image, 0, guides);
        if (!copied) {
            text::print("  (the guides: %s)\n", image == nullptr ? "none" : (finished ? "not read back" : "work not finished"));
        }
        read = read && copied;
    }
    if (layer != nullptr) { // (round RG: Ray Reconstruction's transparency layer as the transparencies drew it)
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::Image* const image = render::vulkan::surface_light_layer(state);
        layer->resize(static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8); // (RGBA16F)
        const bool finished = image != nullptr && render::vulkan::finish_work(state);
        const bool copied = finished && state.memory.read_image_level(image, 0, layer);
        if (!copied) {
            text::print("  (the layer: %s)\n", image == nullptr ? "none" : (finished ? "not read back" : "work not finished"));
        }
        read = read && copied;
    }
    read = read && read_inputs(); // (round LD2b)
    read = read && render::vulkan::read_surface(targets.colour, texels); // (after the guides: it ends the frame's work)
    gpu.end_scene();
    gpu.present();
    return read && texels->size() == static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8;
}

void run_decal_layers(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally);
void run_front_layer(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally);
bool floor_point(const Vec3& eye, int x, int y, double height, Vec3* at);
void run_overlay_layers(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally);

void run_per_surface(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("round V - the world lit per surface (its light inputs read by its own shading):\n");
    const Vec3 toward = normalised({core::at(kStreamSun, 0), core::at(kStreamSun, 1), core::at(kStreamSun, 2)});
    const std::array<float, 3> toward_sun = floats(toward);
    rt::set_sun_override(&toward_sun);
    render::vulkan::set_rt_light_settings({});
    render::vulkan::RtShadowSettings shadows;
    shadows.on = true;
    shadows.rays = 1;
    render::vulkan::set_rt_shadow_settings(shadows);
    render::vulkan::set_hdr_settings({.on = true});
    const bool hdr_before = rt::hdr_colour();
    rt::set_hdr_colour(true); // (the game's device: the linear frame - this check's device was made without it)
    rt::set_cel_world({.relit = true, .sun = {1.0F, 1.0F, 1.0F}, .toward = toward_sun});
    // the lighting state: the direct light's share on a level surface kShareDirect (sun x N.L over sun x N.L + sky)
    rt::DayLight day;
    day.on = true;
    day.light = {core::at(toward_sun, 0), core::at(toward_sun, 1), core::at(toward_sun, 2)};
    day.sun = day.light;
    const float up = core::at(toward_sun, 1);
    day.sun_light = {1.0F, 1.0F, 1.0F};
    day.sky_light = {up, up, up}; // (equal to the direct light on a level surface: a share of 1/2)
    rt::set_day_light(day);
    const std::vector<FloorPixel> pixels = floor_pixels(toward);
    const render::GpuSurfaceDesc colour{.width = kTargetWidth,
                                        .height = kTargetHeight,
                                        .format = value::kFormatA16B16G16R16F,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = true};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    Targets targets;
    bool ok = gpu.create_render_target(colour, &targets.colour) == value::kResultOk &&
              gpu.create_depth_surface(depth, &targets.depth) == value::kResultOk;
    const render::vulkan::SurfaceLightStats before = render::vulkan::surface_light_stats();
    const uint64_t primaries_before = render::vulkan::view_primary_passes(); // (round RR4)
    std::array<std::vector<uint8_t>, 5> shots; // floor first, box first, glass, glow, marked
    std::vector<uint8_t> guides;
    std::vector<uint8_t> lit_glow_shot;
    std::vector<uint8_t> lit_glow_guides; // (round RG)
    {
        rt::MaterialId glow_material = 0;
        rt::Material glow_made;
        ok = ok &&
             make_texture_material(gpu, 0xFFFFFFFFU, {1.0, 1.0, 1.0}, rt::Material{}, &lit_glow_draw().texture,
                                   &glow_material, &glow_made) &&
             gpu.create_pixel_shader(kLitGlowShader.data(), static_cast<uint32_t>(kLitGlowShader.size()),
                                     &lit_glow_draw().shader) == value::kResultOk &&
             gpu.create_pixel_shader(kUntexturedShader.data(), static_cast<uint32_t>(kUntexturedShader.size()),
                                     &lit_glow_draw().untextured) == value::kResultOk;
    }
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_guides_forced(true);
    }
    uint64_t frame = 1;
    std::array<InputsRead, 2> orders_in; // (round LD2b: the light inputs of the floor first, the box first)
    for (int pass = 0; ok && pass < 2; ++pass) { // (the second time round: the TLAS of the frame before built)
        inputs_wanted() = &core::at(orders_in, 0);
        ok = draw_per_surface(gpu, targets, meshes, true, Over::kNothing, frame++, &core::at(shots, 0));
        inputs_wanted() = &core::at(orders_in, 1);
        ok = ok && draw_per_surface(gpu, targets, meshes, false, Over::kNothing, frame++, &core::at(shots, 1));
        inputs_wanted() = nullptr;
        ok = ok && draw_per_surface(gpu, targets, meshes, false, Over::kGlass, frame++, &core::at(shots, 2), &guides) &&
             draw_per_surface(gpu, targets, meshes, false, Over::kGlow, frame++, &core::at(shots, 3)) &&
             draw_per_surface(gpu, targets, meshes, false, Over::kLitGlow, frame++, &lit_glow_shot, &lit_glow_guides);
    }
    // a decal (a mark over the whole view: the decals' input x kMark) - a material's edit, lit with its surface
    MarkListener mark;
    rt::add_view_listener(&mark);
    ok = ok && draw_per_surface(gpu, targets, meshes, false, Over::kNothing, frame++, &core::at(shots, 4));
    rt::remove_view_listener(&mark);
    const render::vulkan::SurfaceLightStats after = render::vulkan::surface_light_stats();
    tally->check(ok && after.views > before.views && after.prepassed > before.prepassed,
                 text::format("the views lit per surface: %llu views, %llu draws kept, %llu prepassed, %llu shaded",
                              static_cast<unsigned long long>(after.views - before.views),
                              static_cast<unsigned long long>(after.kept - before.kept),
                              static_cast<unsigned long long>(after.prepassed - before.prepassed),
                              static_cast<unsigned long long>(after.shaded - before.shaded)));
    // (round RR4 - vulkan_restir_di.h view_primary_surfaces) the surface under each pixel found once a view a frame: the
    // sun's pass (the first to ask), ReSTIR DI and ReSTIR GI read the one record - as many primary passes as views lit.
    // Before, the sun's pass asked the scene twice a pixel for what ReSTIR DI's primary pass found again after it.
    const uint64_t primaries = render::vulkan::view_primary_passes() - primaries_before;
    tally->check(ok && primaries == after.views - before.views,
                 text::format("the view's primary surfaces found once a view a frame: %llu passes for %llu views lit",
                              static_cast<unsigned long long>(primaries),
                              static_cast<unsigned long long>(after.views - before.views)));
    const Rgb floor_light = linear_of(core::at(kScene, 0).drawn);
    // order and the shadow
    // (round LD2b - the passes tier gone: the light inputs are ReSTIR DI's and GI's) The floor's colour lit already takes
    // the inputs as its shading reads them (ff_shaders.cpp kLightShare): its colour x the direct share x the sun's traced
    // visibility + its colour x the indirect share x the indirect visibility (0 where ReSTIR GI lit the pixel) + the lamps
    // on the traced albedo (DI's lamps, GI's diffuse) - worked out from the inputs read back from each frame. The box's
    // shadow is the sun's visibility: 0 in it, 1 out of it (one ray). Before, the passes tier's inputs: the colour x
    // (1 - the direct share) in the shadow, x 1 in the sun.
    int lit = 0;
    int shadowed = 0;
    int wrong = 0;
    int differ = 0;
    int shadow_wrong = 0;
    double worst = 0.0;
    for (const FloorPixel& pixel : pixels) {
        if (!ok) {
            break;
        }
        const Rgb first = linear_pixel_at(core::at(shots, 0), pixel.x, pixel.y);
        const Rgb second = linear_pixel_at(core::at(shots, 1), pixel.x, pixel.y);
        bool bad = false;
        for (std::size_t order = 0; order < orders_in.size(); ++order) {
            const InputsRead& in = core::at(orders_in, order);
            const std::array<double, 4> li = rgba_at(in.visibility, pixel.x, pixel.y);
            const std::array<double, 4> on = rgba_at(in.lamps_on, pixel.x, pixel.y);
            const double seen = core::at(li, 0) >= 0.0 ? core::at(li, 0) : 1.0;
            const double share = (core::at(li, 1) * seen) + ((1.0 - core::at(li, 1)) * core::at(li, 2));
            shadow_wrong += std::abs(core::at(li, 0) - (pixel.shadowed ? 0.0 : 1.0)) > 1e-3 ? 1 : 0;
            const Rgb& got = order == 0 ? first : second;
            for (std::size_t c = 0; c < 3; ++c) {
                const double want = (core::at(floor_light, c) * share) + core::at(on, c);
                const double error = std::abs(core::at(got, c) - want);
                worst = std::max(worst, error);
                bad = bad || error > std::max(kLinearTolerance, 0.005 * want);
            }
        }
        for (std::size_t c = 0; c < 3; ++c) {
            differ += std::abs(core::at(first, c) - core::at(second, c)) > 1e-4 ? 1 : 0;
        }
        wrong += bad ? 1 : 0;
        (pixel.shadowed ? shadowed : lit) += 1;
    }
    tally->check(ok && lit > 1000 && shadowed > 300 && wrong == 0 && differ == 0 && shadow_wrong == 0,
                 text::format("the floor drawn blended before and after the box: %d lit and %d shadowed pixels, %d off "
                              "the light model with its inputs (worst %.4f), %d where the sun's visibility isn't the box's "
                              "shadow, %d channels differing between the orders",
                              lit, shadowed, wrong, worst, shadow_wrong, differ));
    // the mark lit with the floor: its albedo x kMark, in the sun and in the shadow alike (before round V the decals
    // multiplied the colour after the light - the same for a diffuse floor; the check is that the mark reaches the
    // surface's shading through its inputs)
    int mark_pixels = 0;
    int mark_wrong = 0;
    double mark_worst = 0.0;
    for (const FloorPixel& pixel : pixels) {
        if (!ok || mark.marked == 0) {
            break;
        }
        const Rgb unmarked = linear_pixel_at(core::at(shots, 1), pixel.x, pixel.y);
        const Rgb got = linear_pixel_at(core::at(shots, 4), pixel.x, pixel.y);
        bool bad = false;
        for (std::size_t c = 0; c < 3; ++c) {
            const double error = std::abs(core::at(got, c) - (core::at(unmarked, c) * kMark));
            mark_worst = std::max(mark_worst, error);
            bad = bad || error > kLinearTolerance;
        }
        ++mark_pixels;
        mark_wrong += bad ? 1 : 0;
    }
    tally->check(ok && mark.marked > 0 && mark_pixels > 1000 && mark_wrong == 0,
                 text::format("a decal is lit with its surface (its albedo x the mark, sun and shadow): %d pixels, %d "
                              "wrong (worst %.4f)",
                              mark_pixels, mark_wrong, mark_worst));
    // glass and glow over the shadow: their own light untouched
    const Rgb glass = linear_of(kGlassColour);
    const Rgb glow = linear_of(kGlowColour);
    constexpr double kGlassAlpha = 128.0 / 255.0;
    int glass_pixels = 0;
    int glass_wrong = 0;
    int glow_pixels = 0;
    int glow_wrong = 0;
    double glass_worst = 0.0;
    double glow_worst = 0.0;
    for (const FloorPixel& pixel : pixels) {
        if (!ok || !pixel.shadowed) {
            continue;
        }
        const Rgb under = linear_pixel_at(core::at(shots, 1), pixel.x, pixel.y);
        if (!through_quad(pixel.x, pixel.y, kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf)) {
            continue;
        }
        {
            const Rgb got = linear_pixel_at(core::at(shots, 2), pixel.x, pixel.y);
            bool bad = false;
            for (std::size_t c = 0; c < 3; ++c) {
                const double want = (kGlassAlpha * core::at(glass, c)) + ((1.0 - kGlassAlpha) * core::at(under, c));
                glass_worst = std::max(glass_worst, std::abs(core::at(got, c) - want));
                bad = bad || std::abs(core::at(got, c) - want) > kLinearTolerance;
            }
            ++glass_pixels;
            glass_wrong += bad ? 1 : 0;
        }
        {
            const Rgb got = linear_pixel_at(core::at(shots, 3), pixel.x, pixel.y);
            bool bad = false;
            for (std::size_t c = 0; c < 3; ++c) {
                const double want = core::at(glow, c) + core::at(under, c);
                glow_worst = std::max(glow_worst, std::abs(core::at(got, c) - want));
                bad = bad || std::abs(core::at(got, c) - want) > kLinearTolerance;
            }
            ++glow_pixels;
            glow_wrong += bad ? 1 : 0;
        }
    }
    tally->check(ok && glass_pixels > 100 && glass_wrong == 0,
                 text::format("glass over the shadow keeps its own light: %d pixels, %d darkened (worst %.4f)",
                              glass_pixels, glass_wrong, glass_worst));
    tally->check(ok && glow_pixels > 100 && glow_wrong == 0,
                 text::format("a glow over the shadow adds its light whole: %d pixels, %d darkened (worst %.4f)",
                              glow_pixels, glow_wrong, glow_worst));
    // (round SKIN - engine/gfx/rt_coverage.h) a blended surface that writes depth: at alpha 0.75 it is the pixel's surface
    // wholly - the picture the same as at alpha 1 (a colour lit already traces nothing behind it) -; (round RR2) at 0.25
    // the floor is, shaded as without it, and the surface is drawn over it as a see-through surface is - the picture of
    // the same quad drawn without writing depth (its alpha's share of its colour over the floor's; and the floor shows:
    // the picture differs from the floor alone and from the alpha-1 one). Before round SKIN, the prepass kept its pixels at least half opaque and
    // its shaded draw was blended over them: at 0.75 a quarter of what the target held there (the floor never shaded under
    // it - here the clear's black; Training's skater: up to 10^4 x its light), at 0.25 drawn over the floor without light
    // inputs of its own. Round SKIN: at 0.25 not there at all without a temporal resolve.
    std::array<std::vector<uint8_t>, 4> cover_shots; // alpha 1, 0.75, 0.25, 0.25 as a see-through surface
    ok = ok && draw_per_surface(gpu, targets, meshes, false, Over::kCoverFull, frame++, &core::at(cover_shots, 0)) &&
         draw_per_surface(gpu, targets, meshes, false, Over::kCoverHigh, frame++, &core::at(cover_shots, 1)) &&
         draw_per_surface(gpu, targets, meshes, false, Over::kCoverLow, frame++, &core::at(cover_shots, 2)) &&
         draw_per_surface(gpu, targets, meshes, false, Over::kCoverLowThrough, frame++, &core::at(cover_shots, 3));
    int cover_pixels = 0;
    int cover_low_seen = 0;
    int cover_high_wrong = 0;
    int cover_low_wrong = 0;
    int cover_seen = 0;
    double cover_worst = 0.0;
    for (const FloorPixel& pixel : pixels) {
        if (!ok || !through_quad(pixel.x, pixel.y, kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf)) {
            continue;
        }
        const Rgb full = linear_pixel_at(core::at(cover_shots, 0), pixel.x, pixel.y);
        const Rgb high = linear_pixel_at(core::at(cover_shots, 1), pixel.x, pixel.y);
        const Rgb low = linear_pixel_at(core::at(cover_shots, 2), pixel.x, pixel.y);
        const Rgb through = linear_pixel_at(core::at(cover_shots, 3), pixel.x, pixel.y);
        bool low_seen = false;
        const Rgb floor_alone = linear_pixel_at(core::at(shots, 1), pixel.x, pixel.y);
        bool high_bad = false;
        bool low_bad = false;
        bool seen = false;
        for (std::size_t c = 0; c < 3; ++c) {
            cover_worst = std::max({cover_worst, std::abs(core::at(high, c) - core::at(full, c)),
                                    std::abs(core::at(low, c) - core::at(through, c))});
            high_bad = high_bad || std::abs(core::at(high, c) - core::at(full, c)) > kLinearTolerance;
            low_bad = low_bad || std::abs(core::at(low, c) - core::at(through, c)) > kLinearTolerance;
            low_seen = low_seen || (std::abs(core::at(low, c) - core::at(floor_alone, c)) > 2.0 * kLinearTolerance &&
                                    std::abs(core::at(low, c) - core::at(full, c)) > 2.0 * kLinearTolerance);
            seen = seen || std::abs(core::at(full, c) - core::at(floor_alone, c)) > 4.0 * kLinearTolerance;
        }
        ++cover_pixels;
        cover_high_wrong += high_bad ? 1 : 0;
        cover_low_wrong += low_bad ? 1 : 0;
        cover_seen += seen ? 1 : 0;
        cover_low_seen += low_seen ? 1 : 0;
    }
    tally->check(ok && cover_pixels > 100 && cover_seen > cover_pixels / 2 && cover_high_wrong == 0 && cover_low_wrong == 0 &&
                     cover_low_seen > cover_pixels / 2,
                 text::format("a blended surface writing depth (a half): %d pixels (%d where it differs from the floor) - at "
                              "alpha 0.75 the alpha-1 picture: %d wrong; at 0.25 the picture of the same quad drawn as a "
                              "see-through surface: %d wrong (worst %.4f), %d pixels neither the floor alone nor the "
                              "alpha-1 picture",
                              cover_pixels, cover_seen, cover_high_wrong, cover_low_wrong, cover_worst, cover_low_seen));
    // Ray Reconstruction's guides (written as with it on): each floor pixel's albedo guide is the floor's own - a colour
    // lit already, its light not separated: the colour lit, as the guide was before round V - also under the glass,
    // which is in front of the surface the inputs were made for and writes none
    int guided = 0;
    int guide_wrong = 0;
    double guide_worst = 0.0;
    constexpr std::size_t kGuideBytes = 16;
    for (const FloorPixel& pixel : pixels) {
        if (!ok || guides.size() < static_cast<std::size_t>(kTargetWidth) * kTargetHeight * kGuideBytes) {
            break;
        }
        const std::size_t at =
            ((static_cast<std::size_t>(pixel.y) * kTargetWidth) + static_cast<std::size_t>(pixel.x)) * kGuideBytes;
        uint32_t albedo = 0;
        uint32_t marked = 0;
        std::memcpy(&albedo, &core::at(guides, at), sizeof(albedo));
        std::memcpy(&marked, &core::at(guides, at + 4), sizeof(marked));
        const Rgb under = linear_pixel_at(core::at(shots, 1), pixel.x, pixel.y);
        bool bad = marked == 0U;
        for (std::size_t c = 0; c < 3; ++c) {
            const double encoded = static_cast<double>((albedo >> (8U * c)) & 0xFFU) / kByteRange;
            // (round LD2b: the guide's 8 bits hold the colour up to 1 - a lamp's light on the floor may pass it)
            const double error = std::abs(rt::linear_from_display(encoded) - std::min(core::at(under, c), 1.0));
            guide_worst = std::max(guide_worst, error);
            bad = bad || error > 0.01;
        }
        ++guided;
        guide_wrong += bad ? 1 : 0;
    }
    tally->check(ok && guided > 1000 && guide_wrong == 0,
                 text::format("Ray Reconstruction's albedo guide is the floor's own (under the glass too): %d pixels, %d "
                              "wrong (worst %.4f)",
                              guided, guide_wrong, guide_worst));
    // (round RG) an added glow lit per pixel, at the floor's depth: the floor's guides stay as they were (NVIDIA's DLSS-RR
    // guide 3.4.1 - the guides are the opaque surface's; the glow's light is in the colour), and its light is its own
    // over the floor's - it reads none of the floor's inputs (the lamps, the traced specular)
    int glow_guided = 0;
    int glow_guide_wrong = 0;
    for (const FloorPixel& pixel : pixels) {
        if (!ok || lit_glow_guides.size() != guides.size() || guides.empty() ||
            !through_quad(pixel.x, pixel.y, kLitGlowOver, -kFloorHalf, 0.0, 0.0, kFloorHalf)) {
            continue;
        }
        const std::size_t at =
            ((static_cast<std::size_t>(pixel.y) * kTargetWidth) + static_cast<std::size_t>(pixel.x)) * kGuideBytes;
        const bool same = std::memcmp(&core::at(guides, at), &core::at(lit_glow_guides, at), kGuideBytes) == 0;
        // (the glass shot's guides are the floor's: the glass writes none - checked above)
        ++glow_guided;
        glow_guide_wrong += same ? 0 : 1;
    }
    tally->check(ok && glow_guided > 1000 && glow_guide_wrong == 0,
                 text::format("a lit glow added at the floor's depth leaves the floor's Ray Reconstruction guides: %d pixels, "
                              "%d overwritten",
                              glow_guided, glow_guide_wrong));
    // (round RG) Ray Reconstruction's transparency layer (NVIDIA's DLSS-RR Integration Guide 3.4.10): with it, the glass
    // (alpha-blended, no depth written) and the glow (added) are drawn into the layer, not the colour - the colour the
    // floor's alone, the layer premultiplied light with in alpha how much it hides: the glass's alpha x its light and
    // its alpha, the glow's light and 0; the layer over the colour (rgb + (1 - a) x the colour) the picture as drawn
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_layer_forced(true);
    }
    std::array<std::vector<uint8_t>, 2> layered_shots;
    std::array<std::vector<uint8_t>, 2> layers;
    ok = ok && draw_per_surface(gpu, targets, meshes, false, Over::kGlass, frame++, &core::at(layered_shots, 0), nullptr,
                                &core::at(layers, 0)) &&
         draw_per_surface(gpu, targets, meshes, false, Over::kGlow, frame++, &core::at(layered_shots, 1), nullptr,
                          &core::at(layers, 1));
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_layer_forced(false);
    }
    for (std::size_t which = 0; which < 2; ++which) {
        const bool glass_case = which == 0;
        const Rgb own = glass_case ? glass : glow;
        const double alpha = glass_case ? kGlassAlpha : 0.0;
        const double light_share = glass_case ? kGlassAlpha : 1.0;
        int pixels_in = 0;
        int colour_wrong = 0;
        int layer_wrong = 0;
        int composed_wrong = 0;
        double layer_worst = 0.0;
        for (const FloorPixel& pixel : pixels) {
            if (!ok || core::at(layers, which).size() < static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8 ||
                !through_quad(pixel.x, pixel.y, kOverFloor, -kFloorHalf, 0.0, 0.0, kFloorHalf)) {
                continue;
            }
            const Rgb floor_only = linear_pixel_at(core::at(shots, 1), pixel.x, pixel.y);
            const Rgb colour_now = linear_pixel_at(core::at(layered_shots, which), pixel.x, pixel.y);
            const Rgb drawn = linear_pixel_at(core::at(shots, glass_case ? 2 : 3), pixel.x, pixel.y);
            const std::size_t at =
                ((static_cast<std::size_t>(pixel.y) * kTargetWidth) + static_cast<std::size_t>(pixel.x)) * 8;
            std::array<double, 4> texel{};
            for (std::size_t c = 0; c < 4; ++c) {
                uint16_t half = 0;
                std::memcpy(&half, &core::at(core::at(layers, which), at + (c * 2)), sizeof(half));
                core::at(texel, c) = half_to_double(half);
            }
            bool colour_bad = false;
            bool layer_bad = std::abs(core::at(texel, 3) - alpha) > kLinearTolerance;
            bool composed_bad = false;
            for (std::size_t c = 0; c < 3; ++c) {
                colour_bad = colour_bad || std::abs(core::at(colour_now, c) - core::at(floor_only, c)) > kLinearTolerance;
                layer_bad = layer_bad || std::abs(core::at(texel, c) - (light_share * core::at(own, c))) > kLinearTolerance;
                const double composed = core::at(texel, c) + ((1.0 - core::at(texel, 3)) * core::at(colour_now, c));
                layer_worst = std::max(layer_worst, std::abs(composed - core::at(drawn, c)));
                composed_bad = composed_bad || std::abs(composed - core::at(drawn, c)) > kLinearTolerance;
            }
            ++pixels_in;
            colour_wrong += colour_bad ? 1 : 0;
            layer_wrong += layer_bad ? 1 : 0;
            composed_wrong += composed_bad ? 1 : 0;
        }
        tally->check(ok && pixels_in > 100 && colour_wrong == 0 && layer_wrong == 0 && composed_wrong == 0,
                     text::format("Ray Reconstruction's transparency layer holds the %s (%d pixels: the colour the floor's "
                                  "alone %d wrong, the layer %d wrong, the layer over the colour vs as drawn %d wrong - "
                                  "worst %.4f)",
                                  glass_case ? "glass" : "glow", pixels_in, colour_wrong, layer_wrong, composed_wrong,
                                  layer_worst));
    }
    // (round CENSUS - the bake ratio retired) The floor as an unlit surface without a light store (its own colours: two
    // vertex colours - the bake's light, 3 x apart): lit per pixel as the rays see it - its material (the texel x the
    // pass colour under the neutral light) lit by the sun's traced visibility on the light model, the colour keeping only
    // its indirect share x the indirect visibility (round LD2b: 0 where ReSTIR GI lit the pixel - GI's diffuse in the lamps
    // input and its specular input in its place; the expectation from the inputs read back). So in the sun its light differs from
    // the shadow's by the light model's sun alone, whatever the vertex colour. Before, the colour was taken by shares:
    // its direct share (the bake x the field's ratio) stood for the sun - 3 x apart between the two colours.
    {
        const View view = view_from(kEye);
        const brdf::Rgb albedo{static_cast<float>(rt::linear_from_display(2.0 * kNoStorePass)),
                               static_cast<float>(rt::linear_from_display(2.0 * kNoStorePass)),
                               static_cast<float>(rt::linear_from_display(2.0 * kNoStorePass))};
        brdf::Material m;
        m.albedo = albedo;
        const float painted_f0 = std::get<0>(rt::material_f0(rt::MaterialKind::kPainted));
        m.f0 = {painted_f0, painted_f0, painted_f0};
        m.roughness = rt::material_values(rt::MaterialKind::kPainted).roughness;
        const float exposure = rt::frame_pre_exposure();
        const brdf::Vec3 floor_up{0.0F, 1.0F, 0.0F};
        const brdf::Vec3 l{static_cast<float>(x_of(toward)), static_cast<float>(y_of(toward)), static_cast<float>(z_of(toward))};
        // (round VEIL: the untextured program's floor too - vertex colour x pass colour x 2, which the per-pixel lighting
        // didn't take: its colour kept by shares)
        for (const auto& [vertex_colour, untextured] : std::array<std::pair<uint32_t, bool>, 4>{
                 {{0xFF404040U, false}, {0xFFC0C0C0U, false}, {0xFF404040U, true}, {0xFFC0C0C0U, true}}}) {
            std::vector<uint8_t> shot;
            InputsRead in;
            bool drew = ok;
            for (int pass = 0; drew && pass < 2; ++pass) {
                inputs_wanted() = &in;
                drew = draw_per_surface(gpu, targets, meshes, true, Over::kNothing, frame++, &shot, nullptr, nullptr,
                                        vertex_colour, untextured);
                inputs_wanted() = nullptr;
            }
            const float bake = static_cast<float>(
                rt::linear_from_display(2.0 * static_cast<double>(vertex_colour & 0xFFU) / 255.0));
            int sunlit = 0;
            int shaded = 0;
            int off_model = 0;
            int shadow_wrong = 0;
            double worst_share = 0.0;
            for (const FloorPixel& pixel : pixels) {
                if (!drew) {
                    break;
                }
                const Seen seen = seen_at(view, pixel.x + 0.5, pixel.y + 0.5);
                const brdf::Vec3 v = brdf::normalise({static_cast<float>(x_of(kEye) - x_of(seen.point)),
                                                      static_cast<float>(y_of(kEye) - y_of(seen.point)),
                                                      static_cast<float>(z_of(kEye) - z_of(seen.point))});
                const float nv = std::max(brdf::dot(floor_up, v), brdf::kLeastCosine);
                // (round LD2b) with the inputs read back: the colour's share of the indirect light (1 - the direct
                // share) x the indirect visibility - 0 where ReSTIR GI lit the pixel -, the lamps input (DI's lamps, GI's
                // diffuse) on the diffuse lobe, the sun x its traced visibility, GI's specular input on E
                const std::array<double, 4> li = rgba_at(in.visibility, pixel.x, pixel.y);
                const std::array<double, 4> lamps_in = rgba_at(in.lamps, pixel.x, pixel.y);
                const std::array<double, 4> specular_in = rgba_at(in.specular, pixel.x, pixel.y);
                const double visible = core::at(li, 0) >= 0.0 ? core::at(li, 0) : 1.0;
                const auto weight = static_cast<float>(core::at(li, 0) >= 0.0
                                                           ? (1.0 - core::at(li, 1)) * core::at(li, 2)
                                                           : (core::at(li, 1) * visible) + ((1.0 - core::at(li, 1)) * core::at(li, 2)));
                const brdf::Rgb kept = brdf::ambient(m, nv, {bake * weight, bake * weight, bake * weight},
                                                     {bake * weight, bake * weight, bake * weight});
                const brdf::Rgb lamps = brdf::ambient(
                    m, nv,
                    {static_cast<float>(core::at(lamps_in, 0)), static_cast<float>(core::at(lamps_in, 1)),
                     static_cast<float>(core::at(lamps_in, 2))},
                    {0.0F, 0.0F, 0.0F});
                const brdf::Rgb e = brdf::specular_albedo(m.f0, nv, m.roughness);
                const auto sun = static_cast<float>(core::at(li, 0) >= 0.0 ? exposure * core::at(li, 0) : 0.0);
                const brdf::Rgb direct = brdf::direct(m, floor_up, v, l, {sun, sun, sun});
                shadow_wrong += std::abs(core::at(li, 0) - (pixel.shadowed ? 0.0 : 1.0)) > 1e-3 ? 1 : 0;
                const Rgb got = linear_pixel_at(shot, pixel.x, pixel.y);
                bool bad = false;
                for (std::size_t c = 0; c < 3; ++c) {
                    const double want = static_cast<double>(core::at(kept, c)) + static_cast<double>(core::at(lamps, c)) +
                                        static_cast<double>(core::at(direct, c)) +
                                        (static_cast<double>(core::at(e, c)) * core::at(specular_in, c));
                    const double error = std::abs(core::at(got, c) - want);
                    worst_share = std::max(worst_share, error / std::max(want, 1e-3));
                    bad = bad || error > kLinearTolerance + (0.02 * want);
                }
                off_model += bad ? 1 : 0;
                (pixel.shadowed ? shaded : sunlit) += 1;
            }
            tally->check(drew && sunlit > 1000 && shaded > 300 && off_model == 0 && shadow_wrong == 0,
                         text::format("a surface without a light store (its own colours 0x%02X%s) lit by the rays' light: "
                                      "%d sunlit and %d shadowed pixels, %d off the light model with its inputs (the sun "
                                      "on its material, the lamps and GI's diffuse and specular, its colour's indirect "
                                      "share x the indirect visibility; worst %.1f %%), %d where the sun's visibility "
                                      "isn't the box's shadow",
                                      vertex_colour & 0xFFU, untextured ? ", untextured" : "", sunlit, shaded, off_model,
                                      100.0 * worst_share, shadow_wrong));
        }
    }
    // (round SKIN2 - ff_shaders.cpp kSurfaceSunGlsl) A lit object's see-through pane (its fragments neither the surface
    // the inputs were made for - the floor is - nor a front layer's: none in this view) beside the box, the box's sun
    // shadow across part of it: lit by its one light, the sun alone (no ambient, no fill, no lamps), so where the box
    // hides the sun from the pane's point it is black, elsewhere lit. Before, such a fragment took its key light whole
    // (light_seen's fallback 1): the pane lit through the box's shadow.
    // (round DEPTH) ... and again with a low sun (13.5 degrees up): the pane's ray starts where every light ray of the
    // list does (local_light_offset off the point). The cel ray's start it took before - 2 units up the normal, 1 along
    // the light - put the ray's start above the plane by more than the shadow's edge allows at a grazing sun: the box's
    // top edge then cut it ~8 units further from the box, so the pane lit inside the box's shadow along its far edge.
    // (round BIND) `scene` in place of the meshes when given (the box a cut-out caster); `shadowed` false: the box casts
    // nothing (its texels' alpha 0) - every pixel lit, in the box's shadow too
    const auto pane_case = [&](const Vec3& toward, const char* what, std::span<const SceneMesh> scene = {},
                               bool shadowed = true) {
        const std::span<const SceneMesh> drawn = scene.empty() ? meshes : scene;
        std::vector<uint8_t> pane;
        InputsRead in;
        bool drew = ok;
        // (round LD2b) the light sequence started again at the first frame, then the frames drawn on with their history:
        // layer 1's disc visibility is a moving average of one-ray frames (vulkan_front_layer.cpp
        // SUN_FRAMES: 16) - the pane's visibility read once it has them all
        constexpr int kPaneFrames = 24;
        for (int pass = 0; drew && pass < kPaneFrames; ++pass) { // (the TLAS of the frame before built from the second)
            inputs_wanted() = &in;
            restart_before_frame() = pass == 0;
            drew = draw_per_surface(gpu, targets, drawn, true, Over::kLitPane, frame++, &pane, nullptr, nullptr, 0, false,
                                    &toward);
            restart_before_frame() = true;
            inputs_wanted() = nullptr;
        }
        const Solid& box = core::at(kScene, 1);
        const auto in_shadow = [&box, &toward](const Vec3& at) {
            return intersect(box, step(at, {0.0, 1.0, 0.0}, 0.5), toward).distance < kNoHit;
        };
        const View view = view_from(kEye);
        int sunlit = 0;
        int shaded = 0;
        int shaded_lit = 0;
        int sunlit_dark = 0;
        double darkest_lit = 1.0e9;
        double brightest_shaded = 0.0;
        constexpr double kPaneStep = 3.0; // (units: a point counted where it and its neighbours this far agree)
        for (int y = 0; drew && y < kRows; ++y) {
            for (int x = 0; x < kColumns; ++x) {
                Vec3 at{};
                if (!through_quad(x, y, kPaneHeight, core::at(kPane, 0), core::at(kPane, 1), core::at(kPane, 2),
                                  core::at(kPane, 3)) ||
                    !floor_point(kEye, x, y, kPaneHeight, &at) || seen_at(view, x + 0.5, y + 0.5).solid != 1) {
                    continue;
                }
                const bool shadow = in_shadow(at);
                bool clear = true;
                for (const Vec3 d : {Vec3{kPaneStep, 0.0, 0.0}, Vec3{-kPaneStep, 0.0, 0.0}, Vec3{0.0, 0.0, kPaneStep},
                                     Vec3{0.0, 0.0, -kPaneStep}}) {
                    clear = clear && in_shadow(step(at, d, 1.0)) == shadow;
                }
                // (round LD2b) ... and the disc's rim agrees: layer 1's disc ray goes to a point of the sun's cone (its
                // penumbra - at a low sun several units wide along the shadow's far edge), where the passes tier's ray went
                // to its centre
                {
                    const Vec3 side = normalised(cross(toward, {0.0, 1.0, 0.0}));
                    const Vec3 lift = normalised(cross(side, toward));
                    for (int k = 0; clear && k < 8; ++k) {
                        const double turn = static_cast<double>(k) * std::numbers::pi / 4.0;
                        const Vec3 rim = normalised(step(step(toward, side, std::cos(turn) * rt::kSunAngularRadius), lift,
                                                         std::sin(turn) * rt::kSunAngularRadius));
                        clear = (intersect(box, step(at, {0.0, 1.0, 0.0}, 0.5), rim).distance < kNoHit) == shadow;
                    }
                    // ... and a unit above and below the pane: layer 1's point is its depth's (R32F) - at this distance
                    // a fraction of a unit off along the view, which a sun 13.5 degrees up moves the shadow's far edge by
                    // 4 x (the old bug this case keeps out moved it by 8 units)
                    for (const double dy : {-1.0, 1.0}) {
                        clear = clear && in_shadow(step(at, {0.0, 1.0, 0.0}, dy)) == shadow;
                    }
                }
                if (!clear) {
                    continue;
                }
                // (round LD2b - ReSTIR GI lights the view) The pane is the view's front layer (layer 1): its key light's
                // visibility the layer's disc ray (front_sun's alpha), the rest of its light layer 1's - GI's indirect
                // light too, so a pane in the box's shadow is no longer black: what holds it to the shadow is the
                // visibility (0 in the shadow, 1 out of it) and its light in the shadow at most the layer's light and
                // specular without the sun's (a white diffuser's: a pane's albedo and E at most 1). Before, the
                // passes tier lit nothing but the key light there.
                const double light = luma_of(linear_pixel_at(pane, x, y));
                const std::array<double, 4> front_sun = rgba_at(in.front_sun, x, y);
                const double seen = core::at(front_sun, 3);
                const std::array<double, 4> layer = rgba_at(in.front_light, x, y);
                const std::array<double, 4> layer_specular = rgba_at(in.front_specular, x, y);
                const double without_sun = luma_of({core::at(layer, 0), core::at(layer, 1), core::at(layer, 2)}) +
                                           luma_of({core::at(layer_specular, 0), core::at(layer_specular, 1),
                                                    core::at(layer_specular, 2)});
                if (shadow && !shadowed) { // (round BIND: the cut-out's holes - lit as in the open)
                    ++shaded;
                    brightest_shaded = std::max(brightest_shaded, light);
                    shaded_lit += seen < 0.5 || light < 0.02 ? 1 : 0; // (here: the dark ones)
                } else if (shadow) {
                    ++shaded;
                    brightest_shaded = std::max(brightest_shaded, light);
                    shaded_lit += seen > 0.5 || light > without_sun + kLinearTolerance ? 1 : 0;
                } else {
                    ++sunlit;
                    darkest_lit = std::min(darkest_lit, light);
                    sunlit_dark += seen < 0.5 || light < 0.02 ? 1 : 0;
                }
            }
        }
        tally->check(drew && sunlit > 1000 && shaded > 300 && shaded_lit == 0 && sunlit_dark == 0,
                     text::format("%s: %d sunlit pixels (darkest %.4f, %d dark), %d in the box's sun shadow (brightest %.4f, "
                                  "%d %s)",
                                  what, sunlit, sunlit > 0 ? darkest_lit : 0.0, sunlit_dark, shaded, brightest_shaded,
                                  shaded_lit, shadowed ? "lit" : "dark"));
    };
    pane_case(toward, "(round SKIN2) a lit object's see-through pane without light inputs traces its key light");
    // (round RR2 - engine/gfx/rt_coverage.h) The same pane alpha-blended and WRITING depth, lit by the light model. At
    // alpha 0.75 it is the pixel's surface (the prepass's, its light the inputs') and the floor behind it shows by the
    // other quarter - traced by its fragments (ff_shaders.cpp surface_behind_traced): three quarters of its own picture
    // at alpha 1 (the pane as the prepass's surface) and a quarter of the light the rays' floor under it sends the eye
    // (its direct light - the sun, the sky - on its ray material). At 0.25 the floor is the pixel's surface and the pane
    // is drawn over it by its second emission (kDepthUnder), lit by its own rays: the see-through pane's picture at that
    // alpha (the front layer's light on it, over the shaded floor). Compared by the pane's mean light - each a one-sample
    // estimate a pixel.
    {
        const auto pane_mean = [&](Over over, double* mean) {
            std::vector<uint8_t> shot;
            bool drew = ok;
            constexpr int kCoverFrames = 24;
            for (int pass = 0; drew && pass < kCoverFrames; ++pass) {
                restart_before_frame() = pass == 0;
                drew = draw_per_surface(gpu, targets, meshes, true, over, frame++, &shot, nullptr, nullptr, 0, false, &toward);
                restart_before_frame() = true;
            }
            const View view = view_from(kEye);
            double sum = 0.0;
            int count = 0;
            for (int y = 0; drew && y < kRows; ++y) {
                for (int x = 0; x < kColumns; ++x) {
                    if (through_quad(x, y, kPaneHeight, core::at(kPane, 0), core::at(kPane, 1), core::at(kPane, 2),
                                     core::at(kPane, 3)) &&
                        seen_at(view, x + 0.5, y + 0.5).solid == 1) {
                        sum += luma_of(linear_pixel_at(shot, x, y));
                        ++count;
                    }
                }
            }
            *mean = count > 0 ? sum / count : 0.0;
            return drew && count > 1000;
        };
        double whole = 0.0;
        double pane_high = 0.0;
        double pane_low = 0.0;
        double cover_whole = 0.0;
        double cover_high = 0.0;
        double cover_low = 0.0;
        const bool drew = pane_mean(Over::kLitPane, &whole) && pane_mean(Over::kLitPaneHigh, &pane_high) &&
                          pane_mean(Over::kLitPaneLow, &pane_low) && pane_mean(Over::kLitCoverWhole, &cover_whole) &&
                          pane_mean(Over::kLitCoverHigh, &cover_high) && pane_mean(Over::kLitCoverLow, &cover_low);
        // the floor's light under the pane: the see-through panes' pictures are alpha x the pane's + (1 - alpha) x it
        constexpr double kHigh = 2.0 * 0x60 / 255.0;
        constexpr double kLow = 2.0 * 0x20 / 255.0;
        const double drawn_floor = ((pane_low * kHigh) - (pane_high * kLow)) / (kHigh - kLow);
        // ... as the raster draws this scene's floor: its drawn colour, a dark grey (kScene's `drawn`) - not the floor the
        // rays meet (its material's albedo 0.8, lit as every ray's hit). What the cover's fragments trace behind them is
        // the rays' floor: its light read back from the picture - (the picture - 0.75 of the alpha-1 one) / 0.25 - is a
        // sunlit grey floor's with the box's shadow across part of it: under the white pane's own, far over the drawn one's
        const double behind = (cover_high - (kHigh * cover_whole)) / (1.0 - kHigh);
        constexpr double kCoverMeanWithin = 0.1; // (one-sample light on a share of the pixel against the layers' own)
        const auto close_to = [](double a, double b) { return std::abs(a - b) <= kCoverMeanWithin * std::max(a, b); };
        tally->check(drew && close_to(cover_low, pane_low) && behind > 0.3 * cover_whole && behind < 0.9 * cover_whole,
                     text::format("(round RR2) a lit blended pane writing depth, the pane's mean light: at alpha 0.75 %.4f = "
                                  "0.75 of its alpha-1 picture %.4f + 0.25 of %.4f traced behind it (the rays' floor - "
                                  "albedo 0.8, part in the box's shadow; the raster's drawn floor there: %.4f), at 0.25 "
                                  "%.4f (the see-through pane at 0.25: %.4f; see-through at 0.75 %.4f, at 1 %.4f)",
                                  cover_high, cover_whole, behind, drawn_floor, cover_low, pane_low, pane_high, whole));
        // (round RR5 - vulkan_surface_light.cpp draw_kept) The parts a half or under are drawn together, after every
        // other draw of the view's shading: the same pane as two draws has two second emissions in ONE run a view.
        // Drawn in place - each after its own kept part - they alternate pipelines with the draws that trace, which
        // the device pays for by the switch (Slam City Jam's hall: 265 such draws a view, 2.4 of the pass's 4.0 ms),
        // and a kept surface drawn later behind one overwrote it.
        {
            const render::vulkan::SurfaceLightStats two_before = render::vulkan::surface_light_stats();
            double cover_two = 0.0;
            const bool drew_two = drew && pane_mean(Over::kLitCoverTwo, &cover_two);
            const render::vulkan::SurfaceLightStats two_after = render::vulkan::surface_light_stats();
            const uint64_t views = two_after.views - two_before.views;
            const uint64_t parts = two_after.under - two_before.under;
            const uint64_t runs = two_after.under_groups - two_before.under_groups;
            tally->check(drew_two && views > 0 && parts >= 2 * views && runs == views &&
                             close_to(cover_two, cover_low),
                         text::format("(round RR5) a view's parts a half or under drawn together: %llu second emissions in "
                                      "%llu runs over %llu views (one run a view that has any; in place: a run each), the "
                                      "pane as two draws %.4f (as one %.4f)",
                                      static_cast<unsigned long long>(parts), static_cast<unsigned long long>(runs),
                                      static_cast<unsigned long long>(views), cover_two, cover_low));
            // ... and the count sees them apart: drawn each in its place (rt dev coverage_under_order 0 - the round's
            // comparison), as many runs as second emissions
            rt::dev::set(rt::dev::Key::kCoverageUnderOrder, 0.0F);
            double cover_apart = 0.0;
            const bool drew_apart = drew && pane_mean(Over::kLitCoverTwo, &cover_apart);
            rt::dev::set(rt::dev::Key::kCoverageUnderOrder, 2.0F);
            const render::vulkan::SurfaceLightStats apart = render::vulkan::surface_light_stats();
            tally->check(drew_apart && apart.under > two_after.under &&
                             apart.under_groups - two_after.under_groups == apart.under - two_after.under &&
                             close_to(cover_apart, cover_two),
                         text::format("(round RR5) ... each in its place (the comparison's switch): %llu second emissions "
                                      "in %llu runs, the pane %.4f",
                                      static_cast<unsigned long long>(apart.under - two_after.under),
                                      static_cast<unsigned long long>(apart.under_groups - two_after.under_groups),
                                      cover_apart));
        }
        // (round RR2 - ff_shaders.cpp light_find_beside) The cover with a soft edge ten pixels wide: its fragments a half
        // or under - the edge's outer half - take the light inputs of its kept part a few pixels along. The same light
        // as with every such fragment tracing its own (rt dev coverage_beside 0), by the band's mean (alpha 0.45 - 0.05
        // over the floor): a wrong pixel read there - the floor's inputs, a pixel off the pane - would show. That the
        // rule takes hold at all is not seen in this picture (the two lights are the same light).
        int across = 0;
        for (int y = 0; y < kRows; ++y) {
            int row = 0;
            for (int x = 0; x < kColumns; ++x) {
                row += through_quad(x, y, kPaneHeight, core::at(kPane, 0), core::at(kPane, 1), core::at(kPane, 2),
                                    core::at(kPane, 3))
                           ? 1
                           : 0;
            }
            across = std::max(across, row);
        }
        // (through_quad counts a quad's inside, 2 units in from each edge)
        constexpr double kInside = 2.0;
        edge_width() =
            across > 0 ? 10.0 * (core::at(kPane, 1) - core::at(kPane, 0) - (2.0 * kInside)) / across : edge_width();
        // (its own frame numbers: the cases after this one keep the frames - the random numbers - they had)
        uint64_t edge_frame = 1ULL << 20U;
        const auto band_mean = [&](bool beside, double* mean, int* pixels) {
            rt::dev::set(rt::dev::Key::kCoverageBeside, beside ? 1.0F : 0.0F);
            std::vector<uint8_t> shot;
            bool drew_band = ok;
            constexpr int kBandFrames = 24;
            for (int pass = 0; drew_band && pass < kBandFrames; ++pass) {
                restart_before_frame() = pass == 0;
                drew_band = draw_per_surface(gpu, targets, meshes, true, Over::kLitCoverEdge, edge_frame++, &shot, nullptr,
                                             nullptr, 0, false, &toward);
                restart_before_frame() = true;
            }
            rt::dev::set(rt::dev::Key::kCoverageBeside, 1.0F);
            const View view = view_from(kEye);
            double sum = 0.0;
            int count = 0;
            for (int y = 0; drew_band && y < kRows; ++y) {
                for (int x = 0; x < kColumns; ++x) {
                    if (through_quad(x, y, kPaneHeight, kEdgeFrom + (0.55 * edge_width()) - kInside,
                                     kEdgeFrom + (0.95 * edge_width()) + kInside, core::at(kPane, 2), core::at(kPane, 3)) &&
                        seen_at(view, x + 0.5, y + 0.5).solid == 1) {
                        sum += luma_of(linear_pixel_at(shot, x, y));
                        ++count;
                    }
                }
            }
            *mean = count > 0 ? sum / count : 0.0;
            *pixels = count;
            return drew_band && count >= 100;
        };
        double edge_beside = 0.0;
        double edge_own = 0.0;
        int edge_pixels = 0;
        bool edge_drew = band_mean(true, &edge_beside, &edge_pixels) && band_mean(false, &edge_own, &edge_pixels);
        // ... and the plain cover drawn once more: the case after this one traces its first frame against the scene of
        // the frame before it (the TLAS a frame late) and averages its sun visibility on from there - left the edged
        // pane's scene, round DEPTH's low sun on the pane has one sunlit pixel in 5800 go dark
        {
            std::vector<uint8_t> shot;
            edge_drew = draw_per_surface(gpu, targets, meshes, true, Over::kLitCoverLow, edge_frame++, &shot, nullptr, nullptr,
                                         0, false, &toward) &&
                        edge_drew;
        }
        tally->check(edge_drew && close_to(edge_beside, edge_own) && edge_beside > 0.0,
                     text::format("(round RR2) a lit blended pane writing depth with a soft edge %d pixels wide, the mean "
                                  "light of the edge's outer half (%d pixels, alpha 0.45 - 0.05): lit by the pane's kept "
                                  "part beside it %.4f, by its own rays %.4f (the pane's alpha-1 picture: %.4f)",
                                  10, edge_pixels, edge_beside, edge_own, cover_whole));
    }
    // (round BIND - ff_shaders.cpp kSurfaceThroughGlsl) The same with the box a cut-out caster (alpha tested - a fence, a
    // grate): the pane's sun ray is the light list's one light ray (ray_light), the cut-out by its alpha. Its texels' alpha
    // 255: it shadows the pane as the solid box; alpha 0: no shadow at all. Before, the ray took the solid casters alone
    // (the cut-outs' mask 0x04 not in it): the pane lit through the opaque cut-out's shadow.
    for (const uint32_t texel : {0xFFFFFFFFU, 0x00FFFFFFU}) {
        render::GpuTexture* cut_texture = nullptr;
        rt::MaterialId cut_material = 0;
        if (!make_cutout_material(gpu, texel, core::at(kScene, 1).albedo, &cut_texture, &cut_material)) {
            tally->check(false, "(round BIND) the cut-out material made");
            continue;
        }
        std::vector<SceneMesh> cut(meshes.begin(), meshes.end());
        core::at(cut, 1).material = cut_material;
        core::at(cut, 1).flags = rt::kWorld | rt::kAlphaTested | rt::kCastsShadow;
        const bool solid = texel == 0xFFFFFFFFU;
        pane_case(toward,
                  solid ? "(round BIND) ... the box a cut-out caster, its texels' alpha 255: its shadow on the pane"
                        : "(round BIND) ... its texels' alpha 0: no shadow on the pane",
                  cut, solid);
        rt::ray_tracing()->remove_material(cut_material);
        gpu.release_texture(cut_texture);
    }
    {
        const Vec3 low = normalised({1.0, 0.25, 0.3});
        const std::array<float, 3> low_sun = floats(low);
        rt::set_sun_override(&low_sun);
        rt::set_cel_world({.relit = true, .sun = {1.0F, 1.0F, 1.0F}, .toward = low_sun});
        rt::DayLight low_day = day;
        low_day.light = low_sun;
        low_day.sun = low_sun;
        rt::set_day_light(low_day);
        pane_case(low, "(round DEPTH) ... with a low sun (13.5 degrees), its ray from the light list's start");
        rt::set_sun_override(&toward_sun);
        rt::set_cel_world({.relit = true, .sun = {1.0F, 1.0F, 1.0F}, .toward = toward_sun});
        rt::set_day_light(day);
    }
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_guides_forced(false);
    }
    run_decal_layers(gpu, meshes, tally); // (round DB: with the lit glow's texture and program)
    run_overlay_layers(gpu, meshes, tally); // (round DECAL: the same)
    run_front_layer(gpu, meshes, tally);  // (round FL: the same)
    if (lit_glow_draw().shader != nullptr) {
        gpu.release_pixel_shader(lit_glow_draw().shader);
        if (lit_glow_draw().untextured != nullptr) {
            gpu.release_pixel_shader(lit_glow_draw().untextured);
        }
    }
    if (lit_glow_draw().texture != nullptr) {
        gpu.release_texture(lit_glow_draw().texture);
    }
    lit_glow_draw() = {};
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
    rt::set_day_light({});
    rt::set_cel_world({});
    render::vulkan::set_hdr_settings({});
    rt::set_hdr_colour(hdr_before);
    render::vulkan::set_rt_shadow_settings({});
    rt::set_sun_override(nullptr);
}

// --- (round DB) decals and painted layers as material layers ---------------------------------------------------------
// The deferred decal's model (UE's DBuffer decals; vulkan_surface_light.h SurfaceInputs::decals / layer): a mark edits
// the surface's material before it is lit, and a layer the game paints over a surface is lit as that surface. A floor
// lit per pixel (a lit object's draw: the single-texture material shader, a white texture, the ambient light alone - an
// even environment of 1 for its diffuse and its specular; its one directional light black), seen from kLayerEye - low
// over it, the far floor at 3 - 7 degrees:
//   - an oil film over the whole view (albedo layer (A, 0), material layer (roughness, F0, 0, 0)): every floor pixel is
//     the light model's for oil alone - A (1 - E) + E, E the specular's directional albedo for oil's F0 and roughness at
//     the pixel's N.V (rt_brdf.h ambient) -, whatever the floor's own material: the layer replaces it (a multiply of the
//     lit colour can't give it), darker than the bare floor and with more specular than a rough layer of the same
//     colour; Ray Reconstruction's guides carry oil's albedo and roughness;
//   - a layer painted over the floor kPaintLift above it (alpha-blended, depth written, its alpha a checker crossing
//     one half - the prepass keeps the paint at some pixels and the floor at the others), both white, the decals'
//     layers a darkening by kMark: every pixel under the paint as the floor alone (the paint and the floor are one
//     surface lit once - before round DB the paint's fragments over the floor's prepass, 0.8 / sin 5 degrees along the
//     ray, kept their own light and showed the checker).
constexpr Vec3 kLayerEye{0.0, 25.0, 320.0};
constexpr double kPaintLift = 0.8;   // (Boston's crosswalk paint over its asphalt)
constexpr double kPaintInset = 20.0; // (the paint a little inside the floor's edge)
constexpr float kOilLinear = 0.033F; // (oil's albedo: the art's 0.2, display-encoded)
constexpr float kRoughLayer = 0.94F; // (a rough layer of oil's colour: the table's ground)
constexpr uint32_t kPaintLow = 0x28FFFFFFU;  // (white, alpha 40: drawn x 2 - 0.31)
constexpr uint32_t kPaintHigh = 0x64FFFFFFU; // (white, alpha 100: drawn x 2 - 0.78)
constexpr double kLayerTolerance = 0.006;
constexpr double kEdgeMargin = 30.0; // (units kept off the quads' edges)
constexpr float kLampsIn = 4.0F;     // (round BIAS) the lamps input set on the oil (a white diffuser's light)

// A 2 x 2 texture of two texels in a checker.
bool make_checker(render::Gpu& gpu, uint32_t one, uint32_t other, render::GpuTexture** texture)
{
    if (gpu.create_texture({.width = kTextureSide,
                            .height = kTextureSide,
                            .levels = 1,
                            .usage = 0,
                            .format = value::kFormatA8R8G8B8,
                            .pool = value::kPoolManaged},
                           texture) != value::kResultOk) {
        *texture = nullptr;
        return false;
    }
    render::GpuLockedRect locked;
    if (gpu.lock_texture(*texture, 0, &locked, nullptr, 0) != value::kResultOk) {
        return false;
    }
    const auto pitch = static_cast<std::size_t>(locked.pitch);
    const std::span<uint8_t> into(static_cast<uint8_t*>(locked.bits), pitch + (kTextureSide * kPixelBytes));
    for (uint32_t row = 0; row < kTextureSide; ++row) {
        for (uint32_t column = 0; column < kTextureSide; ++column) {
            put_word(into, (row * pitch) + (column * kPixelBytes), ((row + column) % 2U) == 0U ? one : other);
        }
    }
    gpu.unlock_texture(*texture, 0);
    return true;
}

// The point on the floor (y = `height`) the eye's ray through the pixel's centre meets, and whether it does.
bool floor_point(const Vec3& eye, int x, int y, double height, Vec3* at)
{
    const View view = view_from(eye);
    const double ndc_x = (2.0 * (x + 0.5) / kTargetWidth) - 1.0;
    const double ndc_y = 1.0 - (2.0 * (y + 0.5) / kTargetHeight);
    const Vec3 direction = normalised(
        step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height), view.back, -1.0));
    if (y_of(direction) >= 0.0) {
        return false;
    }
    *at = step(eye, direction, (height - y_of(eye)) / y_of(direction));
    return true;
}

// A frame of the view lit per surface (from kLayerEye): the floor lit per pixel, the paint over it or not - (round DECAL)
// or `overlay`: the paint as the game's overlay cards (alpha-blended, no depth written) kOverlayLift over the floor, and
// Ray Reconstruction's transparency layer read into `layer` (null: not read).
enum class Paint : uint8_t { kNone, kPainted, kOverlay };
constexpr double kOverlayLift = 3.3; // (Boston's painted shadow cards over their brick walls: 2.7 - 3.3)
bool draw_layers(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes, render::GpuTexture* white,
                 render::GpuTexture* checker, Paint paint, uint64_t frame, std::vector<uint8_t>* texels,
                 std::vector<uint8_t>* guides, std::vector<uint8_t>* layer = nullptr)
{
    using render::GpuRenderState;
    restart_light(); // (round LD2b)
    rt::FrameRecord& record = rt::frame_record();
    record = rt::FrameRecord{};
    record.frame = frame;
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
    gpu.set_viewport({.x = 0, .y = 0, .width = kTargetWidth, .height = kTargetHeight, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, 0xFF000000U, 1.0F, 0);
    rt::view_begins(view_drawn());
    rt::set_world_surfaces_drawing(true);
    draw_scene(gpu, {}); // (the states and the camera)
    gpu.set_render_state(GpuRenderState::kLighting, 1);
    gpu.set_render_state(GpuRenderState::kAmbient, 0xFFFFFFFFU);
    gpu.set_render_state(GpuRenderState::kDiffuseMaterialSource, value::kSourceColour1);
    gpu.set_material({.diffuse = {1, 1, 1, 1}, .ambient = {1, 1, 1, 1}, .specular = {}, .emissive = {}, .power = 0});
    render::GpuLight light{}; // (black: a lit object's draw has a light - it adds nothing)
    light.type = value::kLightDirectional;
    light.direction = {0.0F, -1.0F, 0.0F};
    gpu.set_light(0, light);
    gpu.enable_light(0, true);
    gpu.set_vertex_format(kFvfColourNormal);
    gpu.set_pixel_shader(lit_glow_draw().shader);
    constexpr std::array<float, 4> kHalf{0.5F, 0.5F, 0.5F, 0.5F}; // (c0: x 4 with v0 0.5 - the texel itself)
    gpu.set_pixel_constants(0, kHalf.data(), 1);
    const auto quad = [&gpu](double height, double inset) {
        std::vector<NormalVertex> corners;
        for (const ColourVertex& corner :
             quad_at(height, -kFloorHalf + inset, kFloorHalf - inset, -kFloorHalf + inset, kFloorHalf - inset, 0xFFFFFFFFU)) {
            constexpr float kTiles = 0.1F; // (the checker's texels 5 units across)
            corners.push_back({.position = corner.position,
                               .normal = {0.0F, 1.0F, 0.0F},
                               .colour = corner.colour,
                               .uv = {core::at(corner.position, 0) * kTiles, core::at(corner.position, 2) * kTiles}});
        }
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(corners.size() / 3), corners.data(),
                             sizeof(NormalVertex));
    };
    gpu.set_texture(0, white);
    quad(0.0, 0.0);
    if (paint != Paint::kNone) {
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendSrcAlpha);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendInvSrcAlpha);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, paint == Paint::kOverlay ? 0U : 1U);
        gpu.set_texture(0, checker);
        quad(paint == Paint::kOverlay ? kOverlayLift : kPaintLift, kPaintInset);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    }
    gpu.set_pixel_shader(nullptr);
    gpu.set_texture(0, nullptr);
    gpu.enable_light(0, false);
    gpu.set_render_state(GpuRenderState::kLighting, 0);
    gpu.set_vertex_format(kFvfColour);
    rt::set_world_surfaces_drawing(false);
    rt::opaque_view_drawn(view_drawn());
    bool read = true;
    if (guides != nullptr || layer != nullptr) {
        // (both found before the work is finished for the reads - a new submission: they are the drawing one's) (round
        // DECAL) and Ray Reconstruction's transparency layer (none drawn this view: empty)
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::Image* const guide_image = render::vulkan::surface_light_guides(state);
        render::vulkan::Image* const layer_image = render::vulkan::surface_light_layer(state);
        read = render::vulkan::finish_work(state);
        if (guides != nullptr) {
            guides->resize(static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 16);
            read = read && guide_image != nullptr && state.memory.read_image_level(guide_image, 0, guides);
        }
        if (layer != nullptr) {
            layer->clear();
            if (layer_image != nullptr) {
                layer->resize(static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8);
                read = read && state.memory.read_image_level(layer_image, 0, layer);
            }
        }
    }
    read = read && read_inputs(); // (round LD2b)
    read = read && render::vulkan::read_surface(targets.colour, texels);
    gpu.end_scene();
    gpu.present();
    return read && texels->size() == static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8;
}

void run_decal_layers(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("round DB - decals and painted layers as material layers (the deferred decal's model):\n");
    render::vulkan::set_rt_light_settings({});
    render::vulkan::set_rt_shadow_settings({});
    render::vulkan::set_hdr_settings({.on = true});
    const bool hdr_before = rt::hdr_colour();
    rt::set_hdr_colour(true);
    const std::array<float, 3> up{0.0F, 1.0F, 0.0F};
    rt::set_cel_world({.relit = true, .sun = {1.0F, 1.0F, 1.0F}, .toward = up});
    const render::GpuSurfaceDesc colour{.width = kTargetWidth,
                                        .height = kTargetHeight,
                                        .format = value::kFormatA16B16G16R16F,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = true};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    Targets targets;
    render::GpuTexture* checker = nullptr;
    bool ok = gpu.create_render_target(colour, &targets.colour) == value::kResultOk &&
              gpu.create_depth_surface(depth, &targets.depth) == value::kResultOk &&
              make_checker(gpu, kPaintLow, kPaintHigh, &checker) && lit_glow_draw().texture != nullptr &&
              lit_glow_draw().shader != nullptr;
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_guides_forced(true);
    }
    scene_eye() = kLayerEye;
    const float oil_f0 = rt::brdf::f0_of_index(1.47F);
    constexpr float kOilRoughness = 0.3F;
    std::vector<uint8_t> bare;
    std::vector<uint8_t> oil;
    std::vector<uint8_t> rough;
    std::vector<uint8_t> oil_guides;
    std::vector<uint8_t> floor_marked;
    std::vector<uint8_t> painted_marked;
    uint64_t frame = 1000;
    MarkListener mark;
    for (int pass = 0; ok && pass < 2; ++pass) { // (the second time round: the TLAS of the frame before built)
        ok = draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kNone, frame++, &bare, nullptr);
    }
    rt::add_view_listener(&mark);
    mark.albedo = {kOilLinear, kOilLinear, kOilLinear, 0.0F};
    mark.layer = {kOilRoughness, oil_f0, 0.0F, 0.0F};
    // (round LD2b: each frame's light inputs read back - the light model's expectation is the inputs')
    InputsRead oil_in;
    InputsRead rough_in;
    inputs_wanted() = &oil_in;
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kNone, frame++, &oil, &oil_guides);
    mark.layer = {kRoughLayer, oil_f0, 0.0F, 0.0F};
    inputs_wanted() = &rough_in;
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kNone, frame++, &rough, nullptr);
    inputs_wanted() = nullptr;
    // (round BIAS) the lamps input on oil: none, then kLampsIn
    std::vector<uint8_t> oil_unlit;
    std::vector<uint8_t> oil_lamps;
    mark.layer = {kOilRoughness, oil_f0, 0.0F, 0.0F};
    mark.albedo = {kOilLinear, kOilLinear, kOilLinear, 0.0F};
    mark.lamps = {0.0F, 0.0F, 0.0F, 0.0F};
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kNone, frame++, &oil_unlit, nullptr);
    mark.lamps = {kLampsIn, kLampsIn, kLampsIn, 0.0F};
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kNone, frame++, &oil_lamps, nullptr);
    mark.lamps = {0.0F, 0.0F, 0.0F, -1.0F};
    mark.albedo = {0.0F, 0.0F, 0.0F, kMark};
    mark.layer = {0.0F, 0.0F, 0.0F, 1.0F};
    InputsRead floor_in;
    InputsRead painted_in;
    std::vector<uint8_t> floor_guides;
    std::vector<uint8_t> painted_guides;
    inputs_wanted() = &floor_in;
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kNone, frame++, &floor_marked,
                           &floor_guides);
    inputs_wanted() = &painted_in;
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, checker, Paint::kPainted, frame++, &painted_marked,
                           &painted_guides);
    inputs_wanted() = nullptr;
    rt::remove_view_listener(&mark);
    scene_eye() = kEye;
    tally->check(ok && mark.marked == 6, text::format("the layers' frames drawn and read (%d marked)", mark.marked));
    // the oil film: the light model's for oil alone at each floor pixel
    int oil_pixels = 0;
    int oil_wrong = 0;
    int glossier = 0;
    int guide_wrong = 0;
    double oil_worst = 0.0;
    double specular_oil = 0.0;
    double specular_rough = 0.0;
    const rt::brdf::Material oil_material{.albedo = {kOilLinear, kOilLinear, kOilLinear},
                                          .f0 = {oil_f0, oil_f0, oil_f0},
                                          .roughness = kOilRoughness};
    rt::brdf::Material rough_material = oil_material;
    rough_material.roughness = kRoughLayer;
    for (int y = 0; ok && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            // (kept off the floor's far edge: a pixel row there is 12 units deep)
            if (!floor_point(kLayerEye, x, y, 0.0, &at) || std::abs(x_of(at)) > kFloorHalf - kEdgeMargin ||
                std::abs(z_of(at)) > kFloorHalf - kEdgeMargin) {
                continue;
            }
            const Vec3 toward_eye = normalised(minus(kLayerEye, at));
            const auto n_dot_v = static_cast<float>(y_of(toward_eye));
            // (round LD2b) the light the inputs hold at the pixel (the passes tier's even environment of 1 is gone): the
            // ambient 1 x the indirect visibility (0 where ReSTIR GI lit the pixel) on both lobes, the lamps input
            // (DI's lamps, GI's diffuse) on the diffuse, GI's specular input on E
            const auto light_of = [x, y](const InputsRead& in, rt::brdf::Rgb* diffuse, rt::brdf::Rgb* specular) {
                const std::array<double, 4> li = rgba_at(in.visibility, x, y);
                const double b = core::at(li, 2);
                const std::array<double, 4> lamps_in = rgba_at(in.lamps, x, y);
                const std::array<double, 4> specular_in = rgba_at(in.specular, x, y);
                for (std::size_t c = 0; c < 3; ++c) {
                    core::at(*diffuse, c) = static_cast<float>(b + core::at(lamps_in, c));
                    core::at(*specular, c) = static_cast<float>(b + core::at(specular_in, c));
                }
            };
            rt::brdf::Rgb diffuse{};
            rt::brdf::Rgb specular{};
            light_of(oil_in, &diffuse, &specular);
            rt::brdf::Rgb rough_diffuse{};
            rt::brdf::Rgb rough_specular{};
            light_of(rough_in, &rough_diffuse, &rough_specular);
            const rt::brdf::Rgb want = rt::brdf::ambient(oil_material, n_dot_v, diffuse, specular);
            const rt::brdf::Rgb want_rough = rt::brdf::ambient(rough_material, n_dot_v, rough_diffuse, rough_specular);
            const Rgb got = linear_pixel_at(oil, x, y);
            const Rgb got_rough = linear_pixel_at(rough, x, y);
            bool bad = false;
            for (std::size_t c = 0; c < 3; ++c) {
                const double error = std::abs(core::at(got, c) - core::at(want, c));
                oil_worst = std::max(oil_worst, error);
                bad = bad || error > std::max(kLayerTolerance, 0.03 * core::at(want, c)) ||
                      std::abs(core::at(got_rough, c) - core::at(want_rough, c)) >
                          std::max(kLayerTolerance, 0.03 * core::at(want_rough, c));
            }
            ++oil_pixels;
            oil_wrong += bad ? 1 : 0;
            // (round LD2b) Oil against the rough layer of its colour, under the same inputs (the decals are laid after
            // the inputs are made - they are the surface's light, not its material): oil - rough = (E_oil - E_rough) x
            // (S - A D), so oil is the brighter exactly where the specular input S outweighs its albedo's share of the
            // diffuse light A D. Before, under the passes tier's even environment (S = D = 1): always. The bare floor
            // (`was`): darker under that environment; under GI's light the comparison depends on the floor's own
            // material - not a claim of the model any more (the oil's light is checked above, pixel by pixel).
            const double d = luma_of({core::at(diffuse, 0), core::at(diffuse, 1), core::at(diffuse, 2)});
            const double s = luma_of({core::at(specular, 0), core::at(specular, 1), core::at(specular, 2)});
            const double margin = s - (static_cast<double>(kOilLinear) * d);
            glossier += std::abs(margin) < 0.02 * s || (luma_of(got) > luma_of(got_rough)) == (margin > 0.0) ? 1 : 0;
            const rt::brdf::Rgb e_oil = rt::brdf::specular_albedo(oil_material.f0, n_dot_v, kOilRoughness);
            const rt::brdf::Rgb e_rough = rt::brdf::specular_albedo(rough_material.f0, n_dot_v, kRoughLayer);
            specular_oil += core::at(e_oil, 0);
            specular_rough += core::at(e_rough, 0);
            // Ray Reconstruction's guides: oil's albedo (display-encoded) and roughness
            const std::size_t g = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * 16;
            uint32_t albedo = 0;
            std::memcpy(&albedo, &core::at(oil_guides, g), sizeof(albedo));
            const double guide_albedo = rt::linear_from_display(static_cast<double>(albedo & 0xFFU) / kByteRange);
            const double guide_rough = static_cast<double>((albedo >> 24U) & 0xFFU) / kByteRange;
            guide_wrong += std::abs(guide_albedo - kOilLinear) > 0.01 || std::abs(guide_rough - kOilRoughness) > 1.5 / kByteRange ? 1 : 0;
        }
    }
    const double pixels = std::max(oil_pixels, 1);
    tally->check(ok && oil_pixels > 1000 && oil_wrong == 0,
                 text::format("an oil film is a layer of oil's material, not a multiply of the lit colour: %d floor pixels, %d "
                              "off the light model for oil (and for a rough layer of its colour) - worst %.4f",
                              oil_pixels, oil_wrong, oil_worst));
    tally->check(ok && glossier == oil_pixels && specular_oil > specular_rough,
                 text::format("... against the rough layer of its colour: brighter exactly where the specular input "
                              "outweighs its albedo's share of the diffuse light, at %d of %d pixels (its specular's "
                              "directional albedo %.4f against %.4f, the mean over the floor)",
                              glossier, oil_pixels, specular_oil / pixels, specular_rough / pixels));
    tally->check(ok && oil_pixels > 1000 && guide_wrong == 0,
                 text::format("Ray Reconstruction's albedo guide carries the oil's colour and roughness: %d pixels, %d wrong",
                              oil_pixels, guide_wrong));
    // (round BIAS) the lamps input on the diffuse lobe: A (1 - E) x it at each pixel's N.V - the light model's diffuse
    // (brdf_direct's, the reference's) - not A x it, which counted the light the specular lobe reflects a second time
    int lamp_pixels = 0;
    int lamp_wrong = 0;
    double lamp_got = 0.0;
    double lamp_want = 0.0;
    double lamp_old = 0.0;
    for (int y = 0; ok && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            if (!floor_point(kLayerEye, x, y, 0.0, &at) || std::abs(x_of(at)) > kFloorHalf - kEdgeMargin ||
                std::abs(z_of(at)) > kFloorHalf - kEdgeMargin) {
                continue;
            }
            const auto n_dot_v = static_cast<float>(y_of(normalised(minus(kLayerEye, at))));
            constexpr rt::brdf::Rgb kLamps{kLampsIn, kLampsIn, kLampsIn};
            const rt::brdf::Rgb want = rt::brdf::ambient(oil_material, n_dot_v, kLamps, {0.0F, 0.0F, 0.0F});
            const Rgb lit = linear_pixel_at(oil_lamps, x, y);
            const Rgb unlit = linear_pixel_at(oil_unlit, x, y);
            const double got = core::at(lit, 1) - core::at(unlit, 1);
            const double expected = core::at(want, 1);
            ++lamp_pixels;
            lamp_wrong += std::abs(got - expected) > std::max(kLayerTolerance, 0.03 * expected) ? 1 : 0;
            lamp_got += got;
            lamp_want += expected;
            lamp_old += static_cast<double>(kOilLinear) * kLampsIn;
        }
    }
    tally->check(ok && lamp_pixels > 1000 && lamp_wrong == 0,
                 text::format("the lamps input on the diffuse lobe (A (1 - E), the light model's diffuse): %d pixels, %d off "
                              "it; mean %.5f against %.5f (A x it: %.5f)",
                              lamp_pixels, lamp_wrong, lamp_got / std::max(lamp_pixels, 1), lamp_want / std::max(lamp_pixels, 1),
                              lamp_old / std::max(lamp_pixels, 1)));
    // the painted layer: as the floor alone, at a grazing view
    int paint_pixels = 0;
    int paint_wrong = 0;
    double paint_worst = 0.0;
    int paint_guide_worst = 0;
    for (int y = 0; ok && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            const double inner = kFloorHalf - kPaintInset - kEdgeMargin;
            if (!floor_point(kLayerEye, x, y, kPaintLift, &at) || std::abs(x_of(at)) > inner || std::abs(z_of(at)) > inner) {
                continue;
            }
            // (round LD2b) The paint is one surface with the floor: its material the floor's (the same albedo and specular
            // albedo in Ray Reconstruction's guides - the decals' darkening on both) and its light the light model's with
            // that material and its own inputs - the paint's pixels the prepass kept are ReSTIR GI's points 0.8 units up,
            // their samples their own, so the frames match the model each, not each other to the pixel. Before, under
            // the passes tier's inputs, painted == the floor alone.
            const Rgb floor_only = linear_pixel_at(floor_marked, x, y);
            const Rgb painted = linear_pixel_at(painted_marked, x, y);
            const std::size_t g = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * 16;
            bool bad = false;
            for (int which = 0; which < 2; ++which) {
                const std::vector<uint8_t>& guide = which == 0 ? floor_guides : painted_guides;
                const InputsRead& in = which == 0 ? floor_in : painted_in;
                const Rgb& got = which == 0 ? floor_only : painted;
                uint32_t albedo_word = 0;
                uint32_t specular_word = 0;
                std::memcpy(&albedo_word, &core::at(guide, g), sizeof(albedo_word));
                std::memcpy(&specular_word, &core::at(guide, g + 4), sizeof(specular_word));
                uint32_t floor_word = 0;
                std::memcpy(&floor_word, &core::at(floor_guides, g), sizeof(floor_word));
                // (the paint's material the floor's - (round RR2) to two steps of the guide's bytes: where the paint is the
                // pixel's surface by less than the whole, the rest of its material is the floor's as the rays read it -
                // surface_behind_traced, its texel at the ray's level - not the raster's own texel)
                // (this scene's floor is not the same to the raster and to the rays - its drawn albedo against its ray
                // material's, kScene's 0.8: the paint's guide may lie up to half that gap off the floor's, its share under
                // a half, + 2 steps)
                for (uint32_t c = 0; c < 3; ++c) {
                    const int paint_byte = static_cast<int>((albedo_word >> (8U * c)) & 0xFFU);
                    const int floor_byte = static_cast<int>((floor_word >> (8U * c)) & 0xFFU);
                    const double ray_byte = rt::display_from_linear(core::at(core::at(kScene, 0).albedo, c)) * kByteRange;
                    bad = bad || std::abs(paint_byte - floor_byte) > 2.0 + (0.5 * std::abs(ray_byte - floor_byte));
                    paint_guide_worst = std::max(paint_guide_worst, std::abs(paint_byte - floor_byte));
                }
                const std::array<double, 4> li = rgba_at(in.visibility, x, y);
                const double b = core::at(li, 2);
                const std::array<double, 4> lamps_in = rgba_at(in.lamps, x, y);
                const std::array<double, 4> specular_in = rgba_at(in.specular, x, y);
                for (std::size_t c = 0; c < 3; ++c) {
                    const double a = rt::linear_from_display(static_cast<double>((albedo_word >> (8U * c)) & 0xFFU) / kByteRange);
                    const double e = rt::linear_from_display(static_cast<double>((specular_word >> (8U * c)) & 0xFFU) / kByteRange);
                    const double want = (a * (1.0 - e) * (b + core::at(lamps_in, c))) + (e * (b + core::at(specular_in, c)));
                    const double error = std::abs(core::at(got, c) - want);
                    paint_worst = std::max(paint_worst, error);
                    bad = bad || error > std::max(kLayerTolerance, 0.03 * want);
                }
            }
            ++paint_pixels;
            paint_wrong += bad ? 1 : 0;
        }
    }
    tally->check(ok && paint_pixels > 1000 && paint_wrong == 0,
                 text::format("a layer painted %.1f units over the floor is lit as the floor at a grazing view (the "
                              "checker's alpha either side of one half): %d pixels, %d not the floor's material or off the "
                              "light model with its inputs (worst %.4f; the albedo guide's bytes at most %d off the "
                              "floor's)",
                              kPaintLift, paint_pixels, paint_wrong, paint_worst, paint_guide_worst));
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_guides_forced(false);
    }
    if (checker != nullptr) {
        gpu.release_texture(checker);
    }
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
    rt::set_cel_world({});
    render::vulkan::set_hdr_settings({});
    rt::set_hdr_colour(hdr_before);
}

// --- (round DECAL) the game's overlay cards laid into the surface under them -------------------------------------------
// UE's DBuffer decals for the game's own overlays (vulkan_surface_light.h "laid"): the floor lit per pixel (as round DB's,
// from kLayerEye) and over it an overlay card kOverlayLift above - alpha-blended, no depth written, grey at half alpha:
// Boston's painted shadows. Laid, the floor is one surface with the composite material: its colour as the same floor
// with the decals' inputs set to the card's layer (albedo F (1 - a) + P a - MarkListener), Ray Reconstruction's albedo
// guide the composite, and nothing of the card in the transparency layer (before: the card was a transparency drawn
// there - not denoised - and the guide was the bare floor's).
constexpr uint32_t kOverlayTexel = 0x40404040U; // (grey 64 - 0.251 -, alpha 64: drawn x 2 - 0.502)
constexpr double kOverlayTolerance = 0.02;      // (a share of the expected; half floats and the guide's 8 bits)

void run_overlay_layers(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("round DECAL - the game's overlay cards laid into the surface under them (DBuffer decals):\n");
    render::vulkan::set_rt_light_settings({});
    render::vulkan::set_rt_shadow_settings({});
    render::vulkan::set_hdr_settings({.on = true});
    const bool hdr_before = rt::hdr_colour();
    rt::set_hdr_colour(true);
    const std::array<float, 3> up{0.0F, 1.0F, 0.0F};
    rt::set_cel_world({.relit = true, .sun = {1.0F, 1.0F, 1.0F}, .toward = up});
    const render::GpuSurfaceDesc colour{.width = kTargetWidth,
                                        .height = kTargetHeight,
                                        .format = value::kFormatA16B16G16R16F,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = true};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    Targets targets;
    render::GpuTexture* card = nullptr;
    bool ok = gpu.create_render_target(colour, &targets.colour) == value::kResultOk &&
              gpu.create_depth_surface(depth, &targets.depth) == value::kResultOk &&
              make_checker(gpu, kOverlayTexel, kOverlayTexel, &card) && lit_glow_draw().texture != nullptr &&
              lit_glow_draw().shader != nullptr;
    const auto forced = [](bool on) {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_surface_light_guides_forced(on);
        render::vulkan::set_surface_light_layer_forced(on);
        render::vulkan::set_surface_light_lay_lit_forced(on);
    };
    forced(true);
    scene_eye() = kLayerEye;
    std::vector<uint8_t> bare;
    std::vector<uint8_t> bare_guides;
    std::vector<uint8_t> laid;
    std::vector<uint8_t> laid_guides;
    std::vector<uint8_t> laid_layer;
    std::vector<uint8_t> marked;
    uint64_t frame = 2000;
    for (int pass = 0; ok && pass < 2; ++pass) { // (the second time round: the TLAS of the frame before built)
        ok = draw_layers(gpu, targets, meshes, lit_glow_draw().texture, card, Paint::kNone, frame++, &bare, &bare_guides);
    }
    const uint64_t laid_before = render::vulkan::surface_light_stats().laid;
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, card, Paint::kOverlay, frame++, &laid, &laid_guides,
                           &laid_layer);
    const uint64_t laid_draws = render::vulkan::surface_light_stats().laid - laid_before;
    // the card's layer as the decals' inputs: its albedo P x a over the floor's x (1 - a); its roughness and F0 the floor's
    // (the same program and material)
    const auto paint = static_cast<float>(rt::linear_from_display(64.0 / kByteRange)); // (its albedo the texel's colour)
    const auto a = static_cast<float>(2.0 * 64.0 / kByteRange);                       // (its alpha drawn x 2)
    MarkListener mark;
    mark.albedo = {paint * a, paint * a, paint * a, 1.0F - a};
    mark.layer = {0.0F, 0.0F, 0.0F, 1.0F};
    rt::add_view_listener(&mark);
    ok = ok && draw_layers(gpu, targets, meshes, lit_glow_draw().texture, card, Paint::kNone, frame++, &marked, nullptr);
    rt::remove_view_listener(&mark);
    scene_eye() = kEye;
    forced(false);
    tally->check(ok && mark.marked == 1 && laid_draws >= 1,
                 text::format("the overlay's frames drawn and read (%llu draws laid)", static_cast<unsigned long long>(laid_draws)));
    int pixels = 0;
    int colour_wrong = 0;
    int guide_wrong = 0;
    int in_layer = 0;
    double colour_worst = 0.0;
    double guide_got = 0.0;
    double guide_want = 0.0;
    double guide_floor = 0.0;
    for (int y = 0; ok && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            const double inner = kFloorHalf - kPaintInset - kEdgeMargin;
            if (!floor_point(kLayerEye, x, y, kOverlayLift, &at) || std::abs(x_of(at)) > inner || std::abs(z_of(at)) > inner) {
                continue;
            }
            ++pixels;
            const Rgb got = linear_pixel_at(laid, x, y);
            const Rgb want = linear_pixel_at(marked, x, y);
            bool bad = false;
            for (std::size_t c = 0; c < 3; ++c) {
                const double error = std::abs(core::at(got, c) - core::at(want, c));
                colour_worst = std::max(colour_worst, error);
                bad = bad || error > std::max(kLayerTolerance, kOverlayTolerance * core::at(want, c));
            }
            colour_wrong += bad ? 1 : 0;
            const std::size_t g = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * 16;
            uint32_t floor_word = 0;
            uint32_t laid_word = 0;
            std::memcpy(&floor_word, &core::at(bare_guides, g), sizeof(floor_word));
            std::memcpy(&laid_word, &core::at(laid_guides, g), sizeof(laid_word));
            if (floor_word == 0U) {
                continue; // (no surface wrote the floor's guide there - its far edge)
            }
            const double floor_albedo = rt::linear_from_display(static_cast<double>(floor_word & 0xFFU) / kByteRange);
            const double got_albedo = rt::linear_from_display(static_cast<double>(laid_word & 0xFFU) / kByteRange);
            const double want_albedo = (floor_albedo * (1.0 - a)) + (static_cast<double>(paint) * a);
            guide_got += got_albedo;
            guide_floor += floor_albedo;
            guide_want += want_albedo;
            // (8 bits display-encoded, the floor's own guide read the same way: two steps)
            guide_wrong += std::abs(rt::display_from_linear(got_albedo) - rt::display_from_linear(want_albedo)) > 2.0 / kByteRange ? 1 : 0;
            if (!laid_layer.empty()) {
                const std::size_t l = ((static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x)) * 8;
                const auto alpha = static_cast<uint16_t>(core::at(laid_layer, l + 6) | (core::at(laid_layer, l + 7) << 8U));
                in_layer += half_to_double(alpha) > 0.0 ? 1 : 0;
            }
        }
    }
    tally->check(ok && pixels > 1000 && colour_wrong == 0,
                 text::format("under the card the floor is lit once with the composite material (as the floor with the card's "
                              "layer in the decals' inputs): %d pixels, %d off (worst %.4f)",
                              pixels, colour_wrong, colour_worst));
    tally->check(ok && pixels > 1000 && guide_wrong == 0,
                 text::format("Ray Reconstruction's albedo guide is the composite (mean %.4f, the floor's x (1 - a) + the "
                              "card's x a: %.4f; the floor's %.4f): %d of %d pixels off",
                              guide_got / std::max(pixels, 1), guide_want / std::max(pixels, 1),
                              guide_floor / std::max(pixels, 1), guide_wrong, pixels));
    tally->check(ok && pixels > 1000 && in_layer == 0,
                 text::format("nothing of the card in Ray Reconstruction's transparency layer (it isn't denoised): %d of %d "
                              "pixels covered (the layer %s)",
                              in_layer, pixels, laid_layer.empty() ? "not drawn" : "drawn, its other draws there"));
    if (card != nullptr) {
        gpu.release_texture(card);
    }
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
    rt::set_cel_world({});
    render::vulkan::set_hdr_settings({});
    rt::set_hdr_colour(hdr_before);
}

// --- (round FL) the front layer: see-through surfaces lit by the light list ------------------------------------------
// UE5 Lumen's Front Layer Translucency (vulkan_front_layer.h). The view lit per surface with ReSTIR DI and GI (direct_light
// / indirect_light restir), at night (the relit world's sun none, no sky) under one point lamp: the floor lit per pixel (a
// lit object's draw) and a glass pane kFrontGlassHeight over part of it (the same draw alpha-blended, no depth written).
// The glass is the view's front layer; its light there must be the lamp's as the light list's model sends it (rt_lights.h
// lamp_geometry on a white diffuser facing up, x the colour, the intensity and the frame's pre-exposure) - as the floor's
// lamps input (ReSTIR DI's) is the same model's at its points. The same frames with indirect_light passes (no ReSTIR GI,
// no list): no front layer lit. (round FRONT2) The pane again as a particle (rt::set_particles_drawing): the same light
// in the layer, drawn with its albedo x the layer's light, also when it is recorded again into Ray Reconstruction's
// transparency layer.
constexpr double kFrontGlassHeight = 40.0;
constexpr std::array<double, 4> kFrontGlass{30.0, 130.0, -70.0, 40.0}; // x0, x1, z0, z1
constexpr Vec3 kFrontLamp{-40.0, 120.0, 40.0};
constexpr double kFrontReach = 600.0;
constexpr int kFrontFrames = 40;
constexpr double kFrontLeast = 0.02;    // (pixels compared where the expected light is at least this)
constexpr double kFrontMargin = 4.0;    // (units kept off the quads' and the box's edges)
constexpr double kFrontRatioLow = 0.93;  // the device's light over the model's, its mean over the pixels
constexpr double kFrontRatioHigh = 1.07;
constexpr double kFrontGlassAlpha = 2.0 * 64.0 / 255.0; // (the pane's vertex alpha 0x40: the program's x 2 on v0.a x t0.a)
// (round FRONT2) the same pane as a particle: vertex alpha 0x40, the pass colour 0.25; (round STILL) its colour 0x60 grey -
// the particle system's own colour, its albedo with the program's: 4 x 0x60 / 255 x the white texel x 0.25 = 0.376
// (display). Before, a neutral 0.5 stood in for the vertex colour (taken as the game's light on it).
constexpr uint32_t kParticleFrontColour = 0x40606060U;
constexpr double kParticleFrontGrey = 96.0 / 255.0;
constexpr float kParticleFrontC0 = 0.25F;
constexpr double kRrlParticleHeight = 20.0; // (round RRLAYER: a particle pane under the glass, behind it from the eye)
// (round LAYER) a particle card standing in the air, facing the eye (+z) with the lamp behind it (z 40): no direct light on
// its face - its whole light the bounce off the lamp's pool on the floor in front of it, where the radiance cache has no
// cell (no surface there). Its layer's light against the floor's light integrated over its hemisphere (the floor's albedo
// x the lamp model there, a Lambertian floor; z > the card's): the bounce traced on past the cache's miss.
constexpr double kCardZ = 70.0;
constexpr std::array<double, 4> kCard{-60.0, 40.0, 4.0, 34.0}; // x0, x1, y0, y1
constexpr double kCardFloorStep = 2.0;                        // (the integral's floor cells, units)
constexpr double kCardLeast = 0.002;                          // (pixels compared where the expected light is at least this)
// the device's bounce over the integral's, its mean over the pixels: the floor's painted kind is not quite a Lambertian
// surface of its albedo (its specular lobe takes a share - SHEETS' behind ratio 0.98), the bounce one ray a frame
// (measured 0.974; the old cache-only bounce 0.000)
constexpr double kCardRatioLow = 0.90;
constexpr double kCardRatioHigh = 1.10;
// (round VEIL) a pane without a front layer (ReSTIR GI off) under a lamp across the box from it: height, x0, x1, z0, z1 -
// low beside the box, on the side away from the lamp, so the box's lamp shadow lies across part of it
constexpr std::array<double, 5> kVeilPane{10.0, 14.0, 110.0, -70.0, 70.0};
constexpr Vec3 kVeilLamp{-60.0, 45.0, 0.0};
constexpr double kVeilStep = 3.0; // (units: a point counted where it and its neighbours this far agree on the shadow)

// (round SKIN2) The radiance cache's cell of a point (vulkan_light_list.cpp cache_key's twin: the hash grid's level by
// the distance from the eye the cells were keyed from, the cell, the normal's main axis and side) and whether the cache
// holds it trusted - claimed, with CACHE_TRUSTED_SAMPLES samples since (cache_lookup's
// test). `entries`: restir_gi_read_cache's.
uint32_t cache_hash_cpu(uint32_t x)
{
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}
struct CacheCell {
    bool found = false;
    uint32_t samples = 0;
    uint32_t frames = 0;
};
CacheCell cache_cell_at(const std::vector<uint8_t>& entries, const render::vulkan::FrameLightList& list, const Vec3& at,
                        const Vec3& n)
{
    namespace vk = render::vulkan;
    constexpr uint32_t kStrideWords = 32; // (8 uvec4 an entry)
    const std::array<float, 3> p{static_cast<float>(x_of(at)), static_cast<float>(y_of(at)), static_cast<float>(z_of(at))};
    const float dx = core::at(p, 0) - core::at(list.eye, 0);
    const float dy = core::at(p, 1) - core::at(list.eye, 1);
    const float dz = core::at(p, 2) - core::at(list.eye, 2);
    const float distance = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
    const float level =
        std::max(std::floor(std::log2(std::max(distance * list.cache_cells / vk::kRadianceCacheCellLeast, 1.0F))), 0.0F);
    const float side = vk::kRadianceCacheCellLeast * std::exp2(level);
    std::array<uint32_t, 3> u{};
    for (std::size_t c = 0; c < 3; ++c) {
        core::at(u, c) = static_cast<uint32_t>(static_cast<int32_t>(std::floor(core::at(p, c) / side)));
    }
    const std::array<double, 3> a{std::abs(x_of(n)), std::abs(y_of(n)), std::abs(z_of(n))};
    const uint32_t axis = core::at(a, 0) >= core::at(a, 1) && core::at(a, 0) >= core::at(a, 2) ? 0U
                          : core::at(a, 1) >= core::at(a, 2)                                    ? 1U
                                                                                                : 2U;
    const double along = axis == 0U ? x_of(n) : (axis == 1U ? y_of(n) : z_of(n));
    const uint32_t w = static_cast<uint32_t>(level) | (((axis * 2U) + (along < 0.0 ? 1U : 0U)) << 8U);
    const uint32_t slot =
        cache_hash_cpu(core::at(u, 0) ^ cache_hash_cpu(core::at(u, 1) ^ cache_hash_cpu(core::at(u, 2) ^ cache_hash_cpu(w)))) &
        (vk::kRadianceCacheCapacity - 1U);
    uint32_t check = cache_hash_cpu(core::at(u, 2) ^ cache_hash_cpu(core::at(u, 1) + cache_hash_cpu(core::at(u, 0) ^
                                                                                                    cache_hash_cpu(w ^ 0x9E3779B9U))));
    check = check == 0U ? 1U : check;
    CacheCell cell;
    for (uint32_t k = 0; k < vk::kRadianceCacheProbes; ++k) {
        const std::size_t i = (slot + k) & (vk::kRadianceCacheCapacity - 1U);
        std::array<uint32_t, 4> key{};
        if ((i + 1U) * kStrideWords * sizeof(uint32_t) > entries.size()) {
            break;
        }
        std::memcpy(key.data(), &core::at(entries, i * kStrideWords * sizeof(uint32_t)), sizeof(key));
        if (core::at(key, 0) == check) {
            cell = {.found = true, .samples = core::at(key, 2), .frames = core::at(key, 3)};
            break;
        }
        if (core::at(key, 0) == 0U) {
            break;
        }
    }
    return cell;
}

// A frame of the view: the floor, the glass over it or not; `front` / `lamps` read (RGBA16F each) when given.
bool draw_front(render::Gpu& gpu, const Targets& targets, std::span<const SceneMesh> meshes, std::span<const rt::Light> points,
                bool glass, uint64_t frame, std::vector<uint8_t>* front, std::vector<uint8_t>* lamps,
                std::vector<uint8_t>* colour = nullptr, bool particle = false, std::vector<uint8_t>* layer = nullptr,
                std::vector<uint8_t>* front_specular = nullptr, const std::vector<ColourVertex>* particle_quad = nullptr,
                const std::array<double, 5>* pane = nullptr, const std::array<double, 5>* over_pane = nullptr,
                std::vector<uint8_t>* guide_over = nullptr, bool particle_under = false)
{
    using render::GpuRenderState;
    use_points(points);
    rt::FrameRecord& record = rt::frame_record();
    record = rt::FrameRecord{};
    record.frame = frame;
    record.lights.assign(points.begin(), points.end());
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
    gpu.set_viewport({.x = 0, .y = 0, .width = kTargetWidth, .height = kTargetHeight, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, 0xFF000000U, 1.0F, 0);
    rt::view_begins(view_drawn());
    rt::set_world_surfaces_drawing(true);
    draw_scene(gpu, {}); // (the states and the camera)
    gpu.set_render_state(GpuRenderState::kLighting, 1);
    gpu.set_render_state(GpuRenderState::kAmbient, 0x00000000U);
    gpu.set_render_state(GpuRenderState::kDiffuseMaterialSource, value::kSourceColour1);
    gpu.set_material({.diffuse = {1, 1, 1, 1}, .ambient = {1, 1, 1, 1}, .specular = {}, .emissive = {}, .power = 0});
    render::GpuLight light{}; // (black: a lit object's draw has a light - it adds nothing)
    light.type = value::kLightDirectional;
    light.direction = {0.0F, -1.0F, 0.0F};
    gpu.set_light(0, light);
    gpu.enable_light(0, true);
    gpu.set_vertex_format(kFvfColourNormal);
    gpu.set_pixel_shader(lit_glow_draw().shader);
    constexpr std::array<float, 4> kHalf{0.5F, 0.5F, 0.5F, 0.5F};
    gpu.set_pixel_constants(0, kHalf.data(), 1);
    gpu.set_texture(0, lit_glow_draw().texture);
    const auto quad = [&gpu](double height, double x0, double x1, double z0, double z1, uint32_t colour) {
        std::vector<NormalVertex> corners;
        for (const ColourVertex& corner : quad_at(height, x0, x1, z0, z1, colour)) {
            corners.push_back({.position = corner.position, .normal = {0.0F, 1.0F, 0.0F}, .colour = corner.colour});
        }
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(corners.size() / 3), corners.data(),
                             sizeof(NormalVertex));
    };
    quad(0.0, -kFloorHalf, kFloorHalf, -kFloorHalf, kFloorHalf, 0xFFFFFFFFU);
    if (glass) {
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 0);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendSrcAlpha);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendInvSrcAlpha);
        if (particle_under && !particle) {
            // (round RRLAYER) a particle under the pane (kRrlParticleHeight), drawn before it - behind it from the eye
            gpu.set_render_state(GpuRenderState::kLighting, 0);
            gpu.set_vertex_format(kFvfColour);
            const std::array<float, 4> c0{kParticleFrontC0, kParticleFrontC0, kParticleFrontC0, kParticleFrontC0};
            gpu.set_pixel_constants(0, c0.data(), 1);
            rt::set_particles_drawing(true);
            const std::vector<ColourVertex> corners =
                quad_at(kRrlParticleHeight, core::at(kFrontGlass, 0), core::at(kFrontGlass, 1), core::at(kFrontGlass, 2),
                        core::at(kFrontGlass, 3), kParticleFrontColour);
            gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(corners.size() / 3),
                                 corners.data(), sizeof(ColourVertex));
            rt::set_particles_drawing(false);
            gpu.set_pixel_constants(0, kHalf.data(), 1);
            gpu.set_vertex_format(kFvfColourNormal);
            gpu.set_render_state(GpuRenderState::kLighting, 1);
        }
        if (particle) {
            // (round FRONT2) the pane drawn as the particles are: unlit, no normal, its vertex colour dark (the game's
            // light on it - not its albedo), the pass colour kParticleFrontC0, inside the particle passes
            gpu.set_render_state(GpuRenderState::kLighting, 0);
            gpu.set_vertex_format(kFvfColour);
            const std::array<float, 4> c0{kParticleFrontC0, kParticleFrontC0, kParticleFrontC0, kParticleFrontC0};
            gpu.set_pixel_constants(0, c0.data(), 1);
            rt::set_particles_drawing(true);
            // (round LAYER: `particle_quad` in its place when given)
            const std::vector<ColourVertex> corners =
                particle_quad != nullptr
                    ? *particle_quad
                    : quad_at(kFrontGlassHeight, core::at(kFrontGlass, 0), core::at(kFrontGlass, 1),
                              core::at(kFrontGlass, 2), core::at(kFrontGlass, 3), kParticleFrontColour);
            gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(corners.size() / 3),
                                 corners.data(), sizeof(ColourVertex));
            rt::set_particles_drawing(false);
            gpu.set_pixel_constants(0, kHalf.data(), 1);
            gpu.set_vertex_format(kFvfColourNormal);
            gpu.set_render_state(GpuRenderState::kLighting, 1);
        } else if (pane != nullptr) { // (round VEIL: the pane elsewhere - height, x0, x1, z0, z1)
            quad(core::at(*pane, 0), core::at(*pane, 1), core::at(*pane, 2), core::at(*pane, 3), core::at(*pane, 4),
                 0x40FFFFFFU);
            if (over_pane != nullptr) { // (round DEPTH: a second pane over it, nearer the eye - drawn after, back to front)
                quad(core::at(*over_pane, 0), core::at(*over_pane, 1), core::at(*over_pane, 2), core::at(*over_pane, 3),
                     core::at(*over_pane, 4), 0x40FFFFFFU);
            }
        } else {
            quad(kFrontGlassHeight, core::at(kFrontGlass, 0), core::at(kFrontGlass, 1), core::at(kFrontGlass, 2),
                 core::at(kFrontGlass, 3), 0x40FFFFFFU);
        }
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
    }
    gpu.set_pixel_shader(nullptr);
    gpu.set_texture(0, nullptr);
    gpu.enable_light(0, false);
    gpu.set_render_state(GpuRenderState::kLighting, 0);
    gpu.set_vertex_format(kFvfColour);
    rt::set_world_surfaces_drawing(false);
    rt::opaque_view_drawn(view_drawn());
    bool read = true;
    if (layer != nullptr || guide_over != nullptr) {
        // (round FRONT2) Ray Reconstruction's transparency layer as the transparencies drew it; (round RRLAYER) the
        // see-through surfaces' material over the guides - both taken before the work is submitted (the reads below):
        // the view's images are its submission's
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::Image* const layer_image = render::vulkan::surface_light_layer(state);
        render::vulkan::Image* const over_image = render::vulkan::surface_light_guide_over(state);
        read = (layer == nullptr || layer_image != nullptr) && (guide_over == nullptr || over_image != nullptr) &&
               render::vulkan::finish_work(state);
        for (const auto& [out, image] : {std::pair{layer, layer_image}, std::pair{guide_over, over_image}}) {
            if (read && out != nullptr) {
                out->resize(static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8);
                read = state.memory.read_image_level(image, 0, out);
            }
        }
    }
    if (front != nullptr || lamps != nullptr) {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::FrontLayerImages images;
        render::vulkan::Image* const lamps_image = render::vulkan::surface_light_lamps_input();
        read = render::vulkan::surface_light_front_images(&images) && lamps_image != nullptr &&
               render::vulkan::finish_work(state);
        const std::size_t bytes = static_cast<std::size_t>(kTargetWidth) * kTargetHeight * 8;
        if (read && front != nullptr) {
            front->resize(bytes);
            read = state.memory.read_image_level(images.light, 0, front);
        }
        if (read && lamps != nullptr) {
            lamps->resize(bytes);
            read = state.memory.read_image_level(lamps_image, 0, lamps);
        }
        if (read && front_specular != nullptr) { // (round U2: layer 1's specular input - its reflection over E)
            front_specular->resize(bytes);
            read = state.memory.read_image_level(images.specular, 0, front_specular);
        }
    }
    if (colour != nullptr) {
        read = read && render::vulkan::read_surface(targets.colour, colour);
    }
    gpu.end_scene();
    gpu.present();
    return read;
}

void run_front_layer(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    namespace vk = render::vulkan;
    text::print("round FL - the front layer (see-through surfaces lit by the light list, Lumen's front layer):\n");
    vk::RtLightSettings lights = settings_for(true, 4);
    vk::set_rt_light_settings(lights);
    vk::set_rt_shadow_settings({});
    vk::set_hdr_settings({.on = true});
    const bool hdr_before = rt::hdr_colour();
    rt::set_hdr_colour(true);
    // (the frame's point light switched on by the lighting state: its lamps on - as the fog's case)
    rt::LevelEmitters lamps_on;
    lamps_on.serial = 1;
    rt::set_level_emitters(std::move(lamps_on));
    rt::set_day_light({.on = true, .lamps = 1.0F});
    const std::array<float, 3> up{0.0F, 1.0F, 0.0F};
    rt::set_cel_world({.relit = true, .sun = {0.0F, 0.0F, 0.0F}, .toward = up});
    const render::GpuSurfaceDesc colour{.width = kTargetWidth,
                                        .height = kTargetHeight,
                                        .format = value::kFormatA16B16G16R16F,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = true};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    Targets targets;
    bool ok = gpu.create_render_target(colour, &targets.colour) == value::kResultOk &&
              gpu.create_depth_surface(depth, &targets.depth) == value::kResultOk && lit_glow_draw().texture != nullptr &&
              lit_glow_draw().shader != nullptr;
    const std::array<rt::Light, 1> points{{{.kind = rt::Light::Kind::kPoint,
                                            .colour = {1.0F, 0.9F, 0.7F},
                                            .position = floats(kFrontLamp),
                                            .radius = static_cast<float>(kFrontReach)}}};
    // the frames for the sky's grid and the layer's history, then the layer and the floor's lamps read
    const uint64_t passes_before = vk::front_layer_stats().passes;
    uint64_t frame = 5000;
    std::vector<uint8_t> front;
    std::vector<uint8_t> lamps;
    std::vector<uint8_t> with_glass;
    std::vector<uint8_t> without_glass;
    std::vector<uint8_t> front_specular;
    for (int k = 0; ok && k < kFrontFrames; ++k) {
        const bool last = k + 1 == kFrontFrames;
        ok = draw_front(gpu, targets, meshes, points, true, frame++, last ? &front : nullptr, last ? &lamps : nullptr,
                        last ? &with_glass : nullptr, false, nullptr, last ? &front_specular : nullptr);
    }
    ok = ok && draw_front(gpu, targets, meshes, points, false, frame++, nullptr, nullptr, &without_glass);
    const uint64_t lit = vk::front_layer_stats().passes - passes_before;
    tally->check(ok && lit > 0, text::format("  the layer lit (%llu passes of %d frames)", static_cast<unsigned long long>(lit),
                                             kFrontFrames));
    // the model's light at a point facing up
    rt::Emitter lamp = point_lamp(core::at(points, 0));
    lamp.intensity *= std::clamp(rt::open_sky_lamps(rt::day_light()), 0.0F, 1.0F);
    const bool emitter = lamp.intensity > 0.0F;
    const rt::LampShape shape{.position = lamp.position,
                              .shape = lamp.shape,
                              .axis = lamp.axis,
                              .half_length = lamp.half_length,
                              .core = lamp.core,
                              .reach = lamp.reach};
    const double exposure = rt::frame_pre_exposure();
    const auto model = [&](const Vec3& at) {
        std::array<float, 3> toward{};
        const double g = rt::lamp_geometry(shape, floats(at), up, &toward);
        return Rgb{core::at(lamp.colour, 0) * lamp.intensity * g * exposure, core::at(lamp.colour, 1) * lamp.intensity * g * exposure,
                   core::at(lamp.colour, 2) * lamp.intensity * g * exposure};
    };
    text::print("  (the lamp: %s, intensity %.4f, reach %.0f, core %.1f; the pre-exposure %.4g; at the glass's middle %.4g)\n",
                emitter ? "made" : "none", static_cast<double>(lamp.intensity), static_cast<double>(lamp.reach),
                static_cast<double>(lamp.core), exposure, emitter ? luma_of(model(Vec3{80.0, kFrontGlassHeight, -15.0})) : 0.0);
    const Solid& box = core::at(kScene, 1);
    double glass_got = 0.0;
    double glass_want = 0.0;
    double floor_got = 0.0;
    double floor_want = 0.0;
    int glass_pixels = 0;
    int floor_pixels = 0;
    int shaded_wrong = 0;
    const double x0 = core::at(kFrontGlass, 0);
    const double x1 = core::at(kFrontGlass, 1);
    const double z0 = core::at(kFrontGlass, 2);
    const double z1 = core::at(kFrontGlass, 3);
    for (int y = 0; ok && emitter && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            if (through_quad(x, y, kFrontGlassHeight, x0, x1, z0, z1)) {
                if (!floor_point(kEye, x, y, kFrontGlassHeight, &at) || x_of(at) < x0 + kFrontMargin ||
                    x_of(at) > x1 - kFrontMargin || z_of(at) < z0 + kFrontMargin || z_of(at) > z1 - kFrontMargin) {
                    continue;
                }
                const double want = luma_of(model(at));
                if (want < kFrontLeast) {
                    continue;
                }
                const double layer = luma_of(linear_pixel_at(front, x, y));
                glass_got += layer;
                glass_want += want;
                ++glass_pixels;
                // the pane drawn with it: its white albedo's diffuse lobe x the layer's light - (round BIAS) A (1 - E),
                // E the specular's directional albedo for the painted kind at the pixel's N.V - (round U2) and its specular
                // lobe E x layer 1's specular input (its reflection: the pane's own material on layer 1) - a quarter over
                // the floor behind
                const double drawn = luma_of(linear_pixel_at(with_glass, x, y));
                const double behind = luma_of(linear_pixel_at(without_glass, x, y));
                const auto pane_nv = static_cast<float>(y_of(normalised(minus(kEye, at))));
                const rt::brdf::Rgb pane_e = rt::brdf::specular_albedo(
                    rt::material_f0(rt::MaterialKind::kPainted), pane_nv, rt::material_values(rt::MaterialKind::kPainted).roughness);
                const double expected =
                    (kFrontGlassAlpha * (((1.0 - core::at(pane_e, 1)) * layer) +
                                         (core::at(pane_e, 1) * luma_of(linear_pixel_at(front_specular, x, y))))) +
                    ((1.0 - kFrontGlassAlpha) * behind);
                shaded_wrong += std::abs(drawn - expected) > std::max(0.002, 0.03 * expected) ? 1 : 0;
                continue;
            }
            // the floor where the box neither stands nor shadows nor reflects much (away from it), in the open
            if (!floor_point(kEye, x, y, 0.0, &at) || std::abs(x_of(at)) > kFloorHalf - kEdgeMargin ||
                std::abs(z_of(at)) > kFloorHalf - kEdgeMargin) {
                continue;
            }
            const Seen seen = seen_at(view_from(kEye), x + 0.5, y + 0.5);
            const Vec3 to_lamp = minus(kFrontLamp, at);
            const Hit blocked = intersect(box, Vec3{x_of(at), 0.5, z_of(at)}, normalised(to_lamp));
            if (seen.solid != 1 || blocked.distance < length_of(to_lamp) ||
                (x_of(at) > core::at(box.low, 0) - kEdgeMargin && x_of(at) < core::at(box.high, 0) + kEdgeMargin &&
                 z_of(at) > core::at(box.low, 2) - kEdgeMargin && z_of(at) < core::at(box.high, 2) + kEdgeMargin)) {
                continue;
            }
            const double want = luma_of(model(at));
            if (want < kFrontLeast) {
                continue;
            }
            floor_got += luma_of(linear_pixel_at(lamps, x, y));
            floor_want += want;
            ++floor_pixels;
        }
    }
    const double glass_ratio = glass_want > 0.0 ? glass_got / glass_want : 0.0;
    const double floor_ratio = floor_want > 0.0 ? floor_got / floor_want : 0.0;
    tally->check(ok && emitter && glass_pixels > 500 && glass_ratio >= kFrontRatioLow && glass_ratio <= kFrontRatioHigh,
                 text::format("  the glass pane (the front layer) under the lamp: %d pixels, its light %.4f x the lamp "
                              "model's",
                              glass_pixels, glass_ratio));
    // (the floor behind is read from a separate frame: since ReSTIR DI traces one light ray a pixel with RTXDI's basic
    // bias correction - round BUDGET - its per-pixel frame-to-frame variation passes 3 % at a few pixels; ~4.6 % of them
    // measured. A wrong pane shading misses at most of them, so up to 8 % may be off.)
    tally->check(ok && glass_pixels > 500 && shaded_wrong * 100 <= glass_pixels * 8,
                 text::format("  ... and the pane drawn by it (its albedo x the layer's light over the floor behind): %d of %d "
                              "pixels off",
                              shaded_wrong, glass_pixels));
    tally->check(ok && floor_pixels > 500 && floor_ratio >= kFrontRatioLow && floor_ratio <= kFrontRatioHigh,
                 text::format("  the opaque floor under the same lamp (ReSTIR DI's lamps input): %d pixels, %.4f x the "
                              "model's - the glass / the floor %.4f",
                              floor_pixels, floor_ratio, floor_ratio > 0.0 ? glass_ratio / floor_ratio : 0.0));
    // (round FRONT2) the same pane drawn as a particle (rt::set_particles_drawing - a colour lit already, kLightShare):
    // in the front layer where it covers, its light there the lamp model's as the glass's; drawn as its albedo (the
    // program's with its own vertex colour - round STILL) x the layer's light over the floor behind by its alpha
    std::vector<uint8_t> particle_front;
    std::vector<uint8_t> with_particle;
    for (int k = 0; ok && k < kFrontFrames; ++k) {
        const bool last = k + 1 == kFrontFrames;
        ok = draw_front(gpu, targets, meshes, points, true, frame++, last ? &particle_front : nullptr, nullptr,
                        last ? &with_particle : nullptr, true);
    }
    const double particle_albedo = rt::linear_from_display(static_cast<float>(4.0 * kParticleFrontGrey * kParticleFrontC0));
    double particle_got = 0.0;
    double particle_want = 0.0;
    int particle_pixels = 0;
    int particle_wrong = 0;
    for (int y = 0; ok && emitter && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            if (!through_quad(x, y, kFrontGlassHeight, x0, x1, z0, z1) || !floor_point(kEye, x, y, kFrontGlassHeight, &at) ||
                x_of(at) < x0 + kFrontMargin || x_of(at) > x1 - kFrontMargin || z_of(at) < z0 + kFrontMargin ||
                z_of(at) > z1 - kFrontMargin) {
                continue;
            }
            const double want = luma_of(model(at));
            if (want < kFrontLeast) {
                continue;
            }
            const double layer = luma_of(linear_pixel_at(particle_front, x, y));
            particle_got += layer;
            particle_want += want;
            ++particle_pixels;
            const double drawn = luma_of(linear_pixel_at(with_particle, x, y));
            const double behind = luma_of(linear_pixel_at(without_glass, x, y));
            const double expected = (kFrontGlassAlpha * particle_albedo * layer) + ((1.0 - kFrontGlassAlpha) * behind);
            particle_wrong += std::abs(drawn - expected) > std::max(0.002, 0.03 * expected) ? 1 : 0;
        }
    }
    // the same frames with the transparencies drawn last into Ray Reconstruction's transparency layer (as in the game with
    // it on): the particle recorded again there is still a particle - its layer pixel its alpha x its albedo x the front
    // layer's light (premultiplied), not the game's light on it (its dark vertex colour)
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::set_surface_light_layer_forced(true);
    }
    std::vector<uint8_t> particle_layer;
    for (int k = 0; ok && k < 4; ++k) {
        ok = draw_front(gpu, targets, meshes, points, true, frame++, nullptr, nullptr, nullptr, true,
                        k == 3 ? &particle_layer : nullptr);
    }
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::set_surface_light_layer_forced(false);
    }
    int layered_pixels = 0;
    int layered_wrong = 0;
    for (int y = 0; ok && emitter && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            if (!through_quad(x, y, kFrontGlassHeight, x0, x1, z0, z1) || !floor_point(kEye, x, y, kFrontGlassHeight, &at) ||
                x_of(at) < x0 + kFrontMargin || x_of(at) > x1 - kFrontMargin || z_of(at) < z0 + kFrontMargin ||
                z_of(at) > z1 - kFrontMargin || luma_of(model(at)) < kFrontLeast) {
                continue;
            }
            const double expected = kFrontGlassAlpha * particle_albedo * luma_of(linear_pixel_at(particle_front, x, y));
            const double drawn = luma_of(linear_pixel_at(particle_layer, x, y));
            ++layered_pixels;
            layered_wrong += std::abs(drawn - expected) > std::max(0.002, 0.05 * expected) ? 1 : 0;
        }
    }
    tally->check(ok && layered_pixels > 500 && layered_wrong * 100 <= layered_pixels * 8,
                 text::format("  ... and drawn into Ray Reconstruction's transparency layer (round FRONT2: recorded again "
                              "there, still a particle - its alpha x albedo x the front layer's light): %d of %d pixels off",
                              layered_wrong, layered_pixels));
    const double particle_ratio = particle_want > 0.0 ? particle_got / particle_want : 0.0;
    tally->check(ok && emitter && particle_pixels > 500 && particle_ratio >= kFrontRatioLow &&
                     particle_ratio <= kFrontRatioHigh,
                 text::format("  a particle pane (round FRONT: the front layer where it covers): %d pixels, its light %.4f x "
                              "the lamp model's",
                              particle_pixels, particle_ratio));
    tally->check(ok && particle_pixels > 500 && particle_wrong * 100 <= particle_pixels * 8,
                 text::format("  ... and drawn by it (the program's albedo with its own vertex colour, %.3f, x the layer's light "
                              "over the floor behind): %d of %d pixels off",
                              particle_albedo, particle_wrong, particle_pixels));
    // (round LAYER) the standing card: its light the floor's bounce alone
    const std::vector<ColourVertex> card =
        standing_quad_at(kCardZ, core::at(kCard, 0), core::at(kCard, 1), core::at(kCard, 2), core::at(kCard, 3),
                         kParticleFrontColour);
    std::vector<uint8_t> card_front;
    for (int k = 0; ok && k < kFrontFrames; ++k) {
        const bool last = k + 1 == kFrontFrames;
        ok = draw_front(gpu, targets, meshes, points, true, frame++, last ? &card_front : nullptr, nullptr, nullptr, true,
                        nullptr, nullptr, &card);
    }
    // the floor in front of the card: its cells' radiance toward the card (Lambertian: its albedo x the lamp model there)
    struct FloorCell {
        Vec3 at;
        double radiance;
    };
    std::vector<FloorCell> cells;
    const double floor_albedo = rt::linear_from_display(0.8F);
    for (double x = -kFloorHalf + (kCardFloorStep / 2.0); emitter && x < kFloorHalf; x += kCardFloorStep) {
        for (double z = kCardZ + (kCardFloorStep / 2.0); z < kFloorHalf; z += kCardFloorStep) {
            const Vec3 at{x, 0.0, z};
            cells.push_back({.at = at, .radiance = floor_albedo * luma_of(model(at))});
        }
    }
    const auto card_bounce = [&cells](const Vec3& p) {
        double sum = 0.0;
        for (const FloorCell& cell : cells) {
            const Vec3 d = minus(cell.at, p);
            const double r2 = dot(d, d);
            const double cos_card = z_of(d) / std::sqrt(r2);
            const double cos_floor = y_of(p) / std::sqrt(r2);
            sum += cell.radiance * cos_card * cos_floor / r2;
        }
        return sum * kCardFloorStep * kCardFloorStep / std::numbers::pi;
    };
    double card_got = 0.0;
    double card_want = 0.0;
    int card_pixels = 0;
    for (int y = 0; ok && emitter && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            if (!standing_point(x, y, kCardZ, &at) || x_of(at) < core::at(kCard, 0) + kFrontMargin ||
                x_of(at) > core::at(kCard, 1) - kFrontMargin || y_of(at) < core::at(kCard, 2) + kFrontMargin ||
                y_of(at) > core::at(kCard, 3) - kFrontMargin) {
                continue;
            }
            const double want = card_bounce(at);
            if (want < kCardLeast) {
                continue;
            }
            card_got += luma_of(linear_pixel_at(card_front, x, y));
            card_want += want;
            ++card_pixels;
        }
    }
    const double card_ratio = card_want > 0.0 ? card_got / card_want : 0.0;
    tally->check(ok && emitter && card_pixels > 500 && card_ratio >= kCardRatioLow && card_ratio <= kCardRatioHigh,
                 text::format("  (round LAYER) a particle card in the air, its face away from the lamp: its light the floor's "
                              "bounce (traced on past the radiance cache's miss) - %d pixels, %.4f x the floor's integral "
                              "(mean %.4g)",
                              card_pixels, card_ratio, card_pixels > 0 ? card_want / card_pixels : 0.0));
    // (round U1 LAYERS) round SKIN2's case on the card's radiance cache cells - written by the front layer's own update
    // paths - is gone with those paths: layer 1 is ReSTIR GI's, whose cache is updated from layer 0's surfaces; a point
    // in the air ends no path, so its cells are never read.
    // (round DEPTH - ff_shaders.cpp kSurfaceIndirectGlsl) With ReSTIR GI on, a pane seen through another one: its fragments
    // are neither the inputs' surface nor the front layer's (the pane over it is). A pane low over the floor (5 units: past
    // kLayerLift, not a layer of it) beside the box's lamp-lit wall (a fifth of its sky the wall: its bounce), a second
    // pane high over it covering it in the view. The low pane drawn alone first: as the front layer its points' radiance
    // cache cells are written (round PERF) - the case read here is the cache's hit (a cell never written is a miss: 0). The low pane's own light behind the high one (from the frames with both, the high
    // one alone, the low one alone and neither) against its light as the front layer at the same pixels (the frames with
    // it alone): the same - the lamp, the sky and the bounce. Before, behind the high pane it took the lamp alone (the
    // store's environment, black here, in place of the sky and the bounce).
    // (round BIND) `miss`: the low pane in the air (no surface's cell where it is), drawn behind the high one first - its
    // points' radiance cache cells never written while it is seen through the high pane (checked), so its bounce is
    // traced on there (light_bounce_glsl traced_bounce - the front layer's rule) where before it took 0
    const auto depth_case = [&](const std::array<double, 5>& kLowPane, const std::array<double, 5>& kHighPane,
                                const Vec3& lamp_at, bool miss, double kDepthTolerance, const char* what) {
        vk::set_rt_light_settings(lights);
        const std::array<rt::Light, 1> depth_points{{{.kind = rt::Light::Kind::kPoint,
                                                      .colour = {1.0F, 0.9F, 0.7F},
                                                      .position = floats(lamp_at),
                                                      .radius = static_cast<float>(kFrontReach)}}};
        // (round BIND: the frames' last colours averaged - one-sample estimates; round REMASTER4: every picture's, and
        // enough of them. ReSTIR GI's reuse correlates one frame's estimate with the next: over 16 frames the low pane in
        // the air, its whole light a dim bounce, read 0.73 - 1.45 from one random sequence to another. Round U1 LAYERS:
        // layer 1's light is ReSTIR's one frame estimate where the denoiser is off - these cases' mode)
        const int averaged = miss ? 1024 : 256;
        const auto frames = [&](const std::array<double, 5>* pane, const std::array<double, 5>* over, std::vector<double>* light) {
            light->assign(static_cast<size_t>(kRows) * static_cast<size_t>(kColumns), 0.0);
            for (int k = 0; ok && k < kFrontFrames + averaged; ++k) {
                std::vector<uint8_t> kept;
                const bool keep = k >= kFrontFrames;
                ok = draw_front(gpu, targets, meshes, depth_points, pane != nullptr, frame++, nullptr, nullptr,
                                keep ? &kept : nullptr, false, nullptr, nullptr, nullptr, pane, over);
                for (int y = 0; ok && keep && y < kRows; ++y) {
                    for (int x = 0; x < kColumns; ++x) {
                        core::at(*light, (y * kColumns) + x) += luma_of(linear_pixel_at(kept, x, y)) / averaged;
                    }
                }
            }
        };
        std::vector<double> both;
        std::vector<double> high_only;
        std::vector<double> low_only;
        std::vector<double> neither;
        int missed = 0; // (round BIND: the low pane's points without a trusted cell after its frames behind the high one)
        int cell_points = 0;
        if (!miss) {
            frames(&kLowPane, nullptr, &low_only); // (first: the low pane the front layer - its cells written)
        }
        frames(&kLowPane, &kHighPane, &both);
        if (miss) {
            std::vector<uint8_t> entries;
            vk::FrameLightList list;
            bool read = false;
            {
                vk::Backend& state = vk::backend();
                const std::scoped_lock lock(state.mutex);
                read = vk::restir_gi_read_cache(state, &entries, &list);
            }
            for (double x = core::at(kLowPane, 1) + kFrontMargin; read && x <= core::at(kLowPane, 2) - kFrontMargin; x += 2.0) {
                for (double z = core::at(kLowPane, 3) + kFrontMargin; z <= core::at(kLowPane, 4) - kFrontMargin; z += 2.0) {
                    const CacheCell cell = cache_cell_at(entries, list, Vec3{x, core::at(kLowPane, 0), z}, Vec3{0.0, 1.0, 0.0});
                    ++cell_points;
                    missed += !cell.found || (cell.samples < 32U && cell.frames < 16U) ? 1 : 0;
                }
            }
        }
        frames(&kHighPane, nullptr, &high_only);
        frames(nullptr, nullptr, &neither);
        if (miss) {
            frames(&kLowPane, nullptr, &low_only); // (last: as the front layer)
        }
        const Solid& box = core::at(kScene, 1);
        double behind_sum = 0.0;
        double front_sum = 0.0;
        int pixels = 0;
        for (int y = 0; ok && y < kRows; ++y) {
            for (int x = 0; x < kColumns; ++x) {
                Vec3 at{};
                Vec3 high_at{};
                if (!through_quad(x, y, core::at(kLowPane, 0), core::at(kLowPane, 1), core::at(kLowPane, 2),
                                  core::at(kLowPane, 3), core::at(kLowPane, 4)) ||
                    !through_quad(x, y, core::at(kHighPane, 0), core::at(kHighPane, 1), core::at(kHighPane, 2),
                                  core::at(kHighPane, 3), core::at(kHighPane, 4)) ||
                    !floor_point(kEye, x, y, core::at(kLowPane, 0), &at) ||
                    !floor_point(kEye, x, y, core::at(kHighPane, 0), &high_at) ||
                    x_of(at) < core::at(kLowPane, 1) + kFrontMargin || x_of(at) > core::at(kLowPane, 2) - kFrontMargin ||
                    z_of(at) < core::at(kLowPane, 3) + kFrontMargin || z_of(at) > core::at(kLowPane, 4) - kFrontMargin ||
                    x_of(high_at) < core::at(kHighPane, 1) + kFrontMargin ||
                    x_of(high_at) > core::at(kHighPane, 2) - kFrontMargin ||
                    z_of(high_at) < core::at(kHighPane, 3) + kFrontMargin ||
                    z_of(high_at) > core::at(kHighPane, 4) - kFrontMargin) {
                    continue;
                }
                const Vec3 to_eye = minus(kEye, at);
                if (intersect(box, at, normalised(to_eye)).distance < length_of(to_eye)) {
                    continue;
                }
                // (each pane blends a over what is behind it: both - high alone = (1 - a) a (low - floor); the low one's
                // own colour x a from the differences)
                const int pixel = (y * kColumns) + x;
                const double floor = core::at(neither, pixel);
                const double behind =
                    ((core::at(both, pixel) - core::at(high_only, pixel)) / (1.0 - kFrontGlassAlpha)) +
                    (kFrontGlassAlpha * floor);
                const double front = core::at(low_only, pixel) - ((1.0 - kFrontGlassAlpha) * floor);
                behind_sum += behind;
                front_sum += front;
                ++pixels;
            }
        }
        const double depth_ratio = front_sum > 0.0 ? behind_sum / front_sum : 0.0;
        // (round U1 LAYERS) `miss`: the forward pass's one sample (round SQUARES' named compromise for a layer behind the
        // front one - round U3 replaces it) ends one vertex past the radiance cache's miss (light_bounce_glsl's hit, lit
        // there); layer 1 is ReSTIR GI's now, whose path goes on past a miss (continue_path) - more of the further bounces
        // (the deleted front layer's bounce ended as the forward pass's: 0.93 here). Below layer 1's by at most
        // `kDepthTolerance` + its further bounces' share (kMissFurtherShare), never above it by more than the tolerance.
        constexpr double kMissFurtherShare = 0.05;
        const bool depth_ok = miss ? depth_ratio >= 1.0 - kDepthTolerance - kMissFurtherShare && depth_ratio <= 1.0 + kDepthTolerance
                                   : std::abs(depth_ratio - 1.0) <= kDepthTolerance;
        tally->check(ok && pixels > 300 && depth_ok && (!miss || (cell_points > 20 && missed == cell_points)),
                     text::format("  %s: its light %.4f x its light as the front layer at the same %d pixels (its colour's "
                                  "mean %.4f there)%s",
                                  what, depth_ratio, pixels, pixels > 0 ? front_sum / (pixels * kFrontGlassAlpha) : 0.0,
                                  miss ? text::format("; %d of %d points a miss of the cache", missed, cell_points).c_str()
                                       : ""));
    };
    // (the bounce is ~a tenth of the low pane's light here: the case without it reads ~0.93)
    depth_case({5.0, -26.0, -12.0, -40.0, 40.0}, {40.0, -23.0, -4.0, 16.0, 84.0}, kVeilLamp, false, 0.05,
               "(round DEPTH) with ReSTIR GI, a pane seen through another one");
    // (round BIND) the low pane 20 units up in the air beside the box's wall, the lamp low across it (15 up: under the
    // pane's plane - no direct light on its upper face): its light all the bounce off the lamp-lit wall over it, where no
    // cell of the radiance cache is ever written while it is behind the high pane. Before, 0 there.
    depth_case({20.0, -26.0, -12.0, -40.0, 40.0}, {50.0, -22.0, -6.0, 14.0, 81.0}, Vec3{-60.0, 15.0, 0.0}, true, 0.10,
               "(round BIND) ... the pane in the air, a miss of the radiance cache: its bounce traced on");
    // (round DENOISE - vulkan_denoise.h) Our denoiser on ReSTIR DI and GI's light: the floor and the box's wall lit by the
    // lamp (its light and the bounce off the wall), the camera held - each pixel's deviation over 16 frames and the
    // picture's mean, with the light inputs as ReSTIR wrote them and denoised: the noise far lower, the light the same.
    {
        vk::set_rt_light_settings(lights);
        const std::array<rt::Light, 1> denoise_points{{{.kind = rt::Light::Kind::kPoint,
                                                        .colour = {1.0F, 0.9F, 0.7F},
                                                        .position = floats(kVeilLamp),
                                                        .radius = static_cast<float>(kFrontReach)}}};
        const auto series = [&](vk::DenoiseMode mode, double* deviation, double* mean, std::array<double, 3>* rgb) {
            vk::set_denoise_mode(mode);
            constexpr int kWarm = 64;
            constexpr int kKept = 16;
            std::vector<std::vector<uint8_t>> kept;
            for (int k = 0; ok && k < kWarm + kKept; ++k) {
                std::vector<uint8_t> one;
                ok = draw_front(gpu, targets, meshes, denoise_points, false, frame++, nullptr, nullptr,
                                k >= kWarm ? &one : nullptr);
                if (k >= kWarm) {
                    kept.push_back(std::move(one));
                }
            }
            double deviations = 0.0;
            double means = 0.0;
            int pixels = 0;
            *rgb = {};
            for (int y = 0; ok && y < kRows; ++y) {
                for (int x = 0; x < kColumns; ++x) {
                    double sum = 0.0;
                    double squares = 0.0;
                    for (const std::vector<uint8_t>& one : kept) {
                        const auto c = linear_pixel_at(one, x, y);
                        const double l = luma_of(c);
                        sum += l;
                        squares += l * l;
                        for (std::size_t ch = 0; ch < 3; ++ch) {
                            core::at(*rgb, ch) += core::at(c, ch) / (kKept * kRows * kColumns);
                        }
                    }
                    const double m = sum / kKept;
                    if (!(m > 0.0)) {
                        continue;
                    }
                    deviations += std::sqrt(std::max((squares / kKept) - (m * m), 0.0));
                    means += m;
                    ++pixels;
                }
            }
            *deviation = pixels > 0 ? deviations / pixels : 0.0;
            *mean = pixels > 0 ? means / pixels : 0.0;
        };
        double deviation_off = 0.0;
        double mean_off = 0.0;
        double deviation_on = 0.0;
        double mean_on = 0.0;
        std::array<double, 3> rgb_off{};
        std::array<double, 3> rgb_on{};
        series(vk::DenoiseMode::kOff, &deviation_off, &mean_off, &rgb_off);
        series(vk::DenoiseMode::kOn, &deviation_on, &mean_on, &rgb_on);
        vk::set_denoise_mode(vk::DenoiseMode::kOff);
        const double mean_ratio = mean_off > 0.0 ? mean_on / mean_off : 0.0;
        tally->check(ok && deviation_off > 0.0 && deviation_on <= 0.5 * deviation_off && std::abs(mean_ratio - 1.0) <= 0.03,
                     text::format("  (round DENOISE) our denoiser on ReSTIR's light, the camera held: each pixel's deviation "
                                  "over 16 frames %.5f -> %.5f (x %.3f), the picture's mean %.5f -> %.5f (x %.4f)",
                                  deviation_off, deviation_on, deviation_off > 0.0 ? deviation_on / deviation_off : 0.0,
                                  mean_off, mean_on, mean_ratio));
        // (round U0 COLOUR) the denoiser keeps the light's colour: each channel's mean changed by the same factor (within
        // 1 %) - it demodulates by the albedo and remodulates by the same albedo, its history and filter treat the
        // channels alike; a hue it turned would show as one channel's ratio apart from the others'
        {
            std::array<double, 3> ratio{};
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(ratio, ch) = core::at(rgb_off, ch) > 0.0 ? core::at(rgb_on, ch) / core::at(rgb_off, ch) : 0.0;
            }
            const double most = std::max({ratio[0], ratio[1], ratio[2]});
            const double least = std::min({ratio[0], ratio[1], ratio[2]});
            tally->check(ok && least > 0.0 && (most - least) / most <= 0.01,
                         text::format("  (round U0 COLOUR) our denoiser keeps the colour: each channel's mean denoised over "
                                      "undenoised r %.4f, g %.4f, b %.4f (within 1 %% of each other)",
                                      ratio[0], ratio[1], ratio[2]));
        }
        // (round RR1) The setting's three values where Ray Reconstruction denoises no view (no upscaler here): auto and
        // ours run our denoiser on the opaque surfaces, rr doesn't; the front layer is ours under each (the rule:
        // vulkan_denoise.h denoiser_takes_layer, with the backend's own state).
        {
            const vk::UpscaleSettings kept_upscale = vk::upscale_settings();
            vk::set_denoise_mode(vk::DenoiseMode::kSettings);
            constexpr int kFrames = 4;
            std::array<uint64_t, 3> passes{};
            std::array<bool, 3> zero{};
            std::array<bool, 3> one{};
            const std::array<vk::Denoiser, 3> settings{vk::Denoiser::kAuto, vk::Denoiser::kRr, vk::Denoiser::kOurs};
            for (std::size_t s = 0; s < settings.size(); ++s) {
                vk::UpscaleSettings upscale{};
                upscale.ray_reconstruction = true; // (asked for - and not running: no upscaler)
                upscale.denoiser = core::at(settings, s);
                vk::set_upscale_settings(upscale);
                const uint64_t before = vk::denoise_stats().passes;
                for (int k = 0; ok && k < kFrames; ++k) {
                    ok = draw_front(gpu, targets, meshes, denoise_points, false, frame++, nullptr, nullptr, nullptr);
                }
                core::at(passes, s) = vk::denoise_stats().passes - before;
                vk::Backend& state = vk::backend();
                const std::scoped_lock lock(state.mutex);
                core::at(zero, s) = vk::denoiser_takes_view(state, 0);
                core::at(one, s) = vk::denoiser_takes_view(state, 1);
            }
            vk::set_upscale_settings(kept_upscale);
            vk::set_denoise_mode(vk::DenoiseMode::kOff);
            tally->check(ok && passes[0] == kFrames && zero[0] && passes[1] == 0 && !zero[1] && passes[2] == kFrames && zero[2] &&
                             one[0] && one[1] && one[2],
                         text::format("  (round RR1) the denoiser setting where Ray Reconstruction denoises no view (asked "
                                      "for, no upscaler): our passes in %d frames - auto %llu, rr %llu, ours %llu; the front "
                                      "layer ours under each",
                                      kFrames, static_cast<unsigned long long>(passes[0]),
                                      static_cast<unsigned long long>(passes[1]), static_cast<unsigned long long>(passes[2])));
        }
        // (round DENOISE2) The anti-lag: the lamp dimmed to a quarter, then brought back, the camera held - the frames the
        // denoised picture's mean takes to come within 10 % of the new light (the undenoised light's mean over 16 frames
        // at that level) and to stay there. A light that changes is followed in a few frames, not the slow history's 64.
        const auto picture_mean = [&](const std::vector<uint8_t>& one) {
            double sum = 0.0;
            for (int y = 0; y < kRows; ++y) {
                for (int x = 0; x < kColumns; ++x) {
                    sum += luma_of(linear_pixel_at(one, x, y));
                }
            }
            return sum / (kRows * kColumns);
        };
        const auto lamp_at = [&](float scale) {
            std::array<rt::Light, 1> lamp = denoise_points;
            for (float& channel : lamp[0].colour) {
                channel *= scale;
            }
            return lamp;
        };
        // the undenoised level of each light (16 frames' mean after 32 to settle ReSTIR's own reuse)
        const auto level_of = [&](float scale) {
            vk::set_denoise_mode(vk::DenoiseMode::kOff);
            double sum = 0.0;
            for (int k = 0; ok && k < 48; ++k) {
                std::vector<uint8_t> one;
                ok = draw_front(gpu, targets, meshes, lamp_at(scale), false, frame++, nullptr, nullptr, k >= 32 ? &one : nullptr);
                if (k >= 32) {
                    sum += picture_mean(one);
                }
            }
            return sum / 16.0;
        };
        const double level_full = level_of(1.0F);
        const double level_dim = level_of(0.25F);
        // the frames after the change until the mean is within 10 % of `level` for good (of `frames` drawn)
        const auto settle = [&](float from, float to, double level, vk::DenoiseMode mode) {
            vk::set_denoise_mode(mode);
            for (int k = 0; ok && k < 96; ++k) {
                ok = draw_front(gpu, targets, meshes, lamp_at(from), false, frame++, nullptr, nullptr, nullptr);
            }
            constexpr int kFrames = 64;
            int settled = kFrames;
            for (int k = 0; ok && k < kFrames; ++k) {
                std::vector<uint8_t> one;
                ok = draw_front(gpu, targets, meshes, lamp_at(to), false, frame++, nullptr, nullptr, &one);
                const bool within = std::abs(picture_mean(one) - level) <= 0.1 * level;
                if (!within) {
                    settled = kFrames;
                } else if (settled == kFrames) {
                    settled = k + 1;
                }
            }
            vk::set_denoise_mode(vk::DenoiseMode::kOff);
            return settled;
        };
        const int dimmed_raw = settle(1.0F, 0.25F, level_dim, vk::DenoiseMode::kOff);
        const int brightened_raw = settle(0.25F, 1.0F, level_full, vk::DenoiseMode::kOff);
        const int dimmed = settle(1.0F, 0.25F, level_dim, vk::DenoiseMode::kOn);
        const int brightened = settle(0.25F, 1.0F, level_full, vk::DenoiseMode::kOn);
        // The fast history alone (its 1 / 6 a frame) comes within 10 % of a step to a quarter after 19 frames, of one back
        // after 11; the slow history alone (1 / 64) after 216 and 128. The anti-lag restarts the slow one from the fast one
        // once they part by 3 of a frame's deviations (round DENOISE2: the window's frames counted as one sample - before,
        // as 6: 28 / 19 frames here, and restarts on noise).
        constexpr int kMostFrames = 40;
        tally->check(ok && level_dim > 0.0 && dimmed <= dimmed_raw + kMostFrames && brightened <= brightened_raw + kMostFrames,
                     text::format("  (round DENOISE2) the anti-lag: the lamp dimmed to a quarter - the denoised light within "
                                  "10 %% of the new level after %d frames (undenoised %d), brought back after %d (%d); at "
                                  "most %d more (the fast history alone: 19 / 11, the slow alone: 216 / 128)",
                                  dimmed, dimmed_raw, brightened, brightened_raw, kMostFrames));
    }
    // (round RRLAYER) the glass pane - a see-through surface the front layer lights, not a particle - with Ray
    // Reconstruction's transparency layer and guides (as in the game with it on): drawn in the colour Ray Reconstruction
    // resolves, as without them (RR lays its transparency layer over each output frame as given, resampled at the jitter,
    // without a history - a still surface there moved), nothing of it in the transparency layer, and its material laid
    // over the guides by its coverage (the albedo guide then the composite the colour holds)
    // (last in the case: its frames' cache and reservoirs don't change the cases above)
    vk::set_rt_light_settings(lights);
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::set_surface_light_layer_forced(true);
        vk::set_surface_light_guides_forced(true);
    }
    const vk::SurfaceLightStats stats_before = vk::surface_light_stats();
    std::vector<uint8_t> glass_colour;
    std::vector<uint8_t> glass_front;
    std::vector<uint8_t> glass_specular; // (round U2: layer 1's specular input)
    std::vector<uint8_t> glass_over;
    for (int k = 0; ok && k < kFrontFrames; ++k) {
        const bool last = k + 1 == kFrontFrames;
        // (the splat's emitters none: a frame whose layer has nothing drawn into it gives none - read as all clear)
        ok = draw_front(gpu, targets, meshes, points, true, frame++, last ? &glass_front : nullptr, nullptr,
                        last ? &glass_colour : nullptr, false, nullptr, last ? &glass_specular : nullptr, nullptr, nullptr,
                        nullptr, last ? &glass_over : nullptr);
    }
    const vk::SurfaceLightStats stats_after = vk::surface_light_stats();
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::set_surface_light_layer_forced(false);
        vk::set_surface_light_guides_forced(false);
    }
    // ... and a particle under the pane (behind it from the eye, drawn before it): in the transparency layer, seen through
    // the pane - its alpha x albedo x the front layer's light (the pane's: the nearest see-through surface) x (1 - the
    // pane's alpha) (kLayerBehind)
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::set_surface_light_layer_forced(true);
        vk::set_surface_light_guides_forced(true);
    }
    std::vector<uint8_t> under_layer;
    std::vector<uint8_t> under_front;
    for (int k = 0; ok && k < kFrontFrames; ++k) {
        const bool last = k + 1 == kFrontFrames;
        ok = draw_front(gpu, targets, meshes, points, true, frame++, last ? &under_front : nullptr, nullptr, nullptr, false,
                        last ? &under_layer : nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true);
    }
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::set_surface_light_layer_forced(false);
        vk::set_surface_light_guides_forced(false);
    }
    const double under_albedo = rt::linear_from_display(static_cast<float>(4.0 * kParticleFrontGrey * kParticleFrontC0));
    int under_pixels = 0;
    int under_wrong = 0;
    for (int y = 0; ok && emitter && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            Vec3 below{};
            if (!through_quad(x, y, kFrontGlassHeight, x0, x1, z0, z1) || !through_quad(x, y, kRrlParticleHeight, x0, x1, z0, z1) ||
                !floor_point(kEye, x, y, kFrontGlassHeight, &at) || !floor_point(kEye, x, y, kRrlParticleHeight, &below) ||
                x_of(at) < x0 + kFrontMargin || x_of(at) > x1 - kFrontMargin || z_of(at) < z0 + kFrontMargin ||
                z_of(at) > z1 - kFrontMargin || x_of(below) < x0 + kFrontMargin || x_of(below) > x1 - kFrontMargin ||
                z_of(below) < z0 + kFrontMargin || z_of(below) > z1 - kFrontMargin || luma_of(model(at)) < kFrontLeast) {
                continue;
            }
            const double expected = kFrontGlassAlpha * under_albedo * luma_of(linear_pixel_at(under_front, x, y)) *
                                    (1.0 - kFrontGlassAlpha);
            const double drawn = luma_of(linear_pixel_at(under_layer, x, y));
            const double coverage = half_alpha_at(under_layer, x, y);
            ++under_pixels;
            under_wrong += std::abs(drawn - expected) > std::max(0.002, 0.05 * expected) ||
                                   std::abs(coverage - (kFrontGlassAlpha * (1.0 - kFrontGlassAlpha))) > 0.01
                               ? 1
                               : 0;
        }
    }
    tally->check(ok && under_pixels > 300 && under_wrong * 100 <= under_pixels * 8,
                 text::format("  ... a particle behind it in the transparency layer seen through it (x (1 - its alpha), "
                              "colour and coverage): %d of %d pixels off",
                              under_wrong, under_pixels));
    std::vector<uint8_t> glass_behind; // (the floor without the pane, the next frame)
    ok = ok && draw_front(gpu, targets, meshes, points, false, frame++, nullptr, nullptr, &glass_behind);
    int over_pixels = 0;
    int over_wrong = 0;
    const uint64_t over_layered = stats_after.layered - stats_before.layered;
    const uint64_t over_guided = stats_after.guided - stats_before.guided;
    int over_shaded_wrong = 0;
    double over_albedo = 0.0;
    for (int y = 0; ok && emitter && y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            Vec3 at{};
            if (!through_quad(x, y, kFrontGlassHeight, x0, x1, z0, z1) || !floor_point(kEye, x, y, kFrontGlassHeight, &at) ||
                x_of(at) < x0 + kFrontMargin || x_of(at) > x1 - kFrontMargin || z_of(at) < z0 + kFrontMargin ||
                z_of(at) > z1 - kFrontMargin || luma_of(model(at)) < kFrontLeast) {
                continue;
            }
            ++over_pixels;
            // its coverage and its albedo (white: 1) laid over the guides, premultiplied
            const double a = half_alpha_at(glass_over, x, y);
            const double albedo = a > 0.0 ? luma_of(linear_pixel_at(glass_over, x, y)) / a : 0.0;
            over_albedo += albedo;
            over_wrong += std::abs(a - kFrontGlassAlpha) > 0.01 || std::abs(albedo - 1.0) > 0.03 ? 1 : 0;
            // the colour: the pane as without Ray Reconstruction (its diffuse lobe x the layer's light, round U2 its specular
            // lobe x layer 1's specular input, over the floor)
            const auto pane_nv = static_cast<float>(y_of(normalised(minus(kEye, at))));
            const rt::brdf::Rgb pane_e = rt::brdf::specular_albedo(
                rt::material_f0(rt::MaterialKind::kPainted), pane_nv, rt::material_values(rt::MaterialKind::kPainted).roughness);
            const double expected = (kFrontGlassAlpha * (((1.0 - core::at(pane_e, 1)) * luma_of(linear_pixel_at(glass_front, x, y))) +
                                                         (core::at(pane_e, 1) * luma_of(linear_pixel_at(glass_specular, x, y))))) +
                                    ((1.0 - kFrontGlassAlpha) * luma_of(linear_pixel_at(glass_behind, x, y)));
            const double drawn = luma_of(linear_pixel_at(glass_colour, x, y));
            over_shaded_wrong += std::abs(drawn - expected) > std::max(0.002, 0.03 * expected) ? 1 : 0;
        }
    }
    tally->check(ok && over_pixels > 500 && over_layered == 0 && over_guided == static_cast<uint64_t>(kFrontFrames) &&
                     over_shaded_wrong * 100 <= over_pixels * 8,
                 text::format("  (round RRLAYER) the glass pane with Ray Reconstruction's transparency layer and guides: drawn "
                              "in the colour as without them - %d of %d pixels off -, drawn into the transparency layer %llu "
                              "times, over the guides %llu (of %d frames)",
                              over_shaded_wrong, over_pixels, static_cast<unsigned long long>(over_layered),
                              static_cast<unsigned long long>(over_guided), kFrontFrames));
    tally->check(ok && over_pixels > 500 && over_wrong * 100 <= over_pixels,
                 text::format("  ... its material laid over the guides by its coverage (%.3f; its albedo 1): %d of %d pixels "
                              "off (albedo %.3f on average)",
                              kFrontGlassAlpha, over_wrong, over_pixels,
                              over_pixels > 0 ? over_albedo / static_cast<double>(over_pixels) : 0.0));
    vk::set_rt_light_settings({});
    rt::set_level_emitters({});
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
    rt::set_cel_world({});
    vk::set_hdr_settings({});
    rt::set_hdr_colour(hdr_before);
}

// --- (round O - the audit's O1) the occlusion never takes the direct light --------------------------------------------
// The box drawn as an object lit by the one light (rt::ObjectLight, linear - render_pc/pc_lights.h OneLightSent),
// rt_ao on (its rays find the floor round the box's foot): lit by its key light alone - the sun from (1, 1, 1), nothing
// of the indirect -, the faces toward it are as drawn with the occlusion on and off (the occlusion takes the indirect
// light's share: none); lit by the indirect light alone (the probe's c0), the same faces are darkened near the floor.
void run_ao_direct(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("the occlusion takes the indirect light alone (round O):\n");
    std::vector<SceneMesh> scene(meshes.begin(), meshes.end());
    scene.back().flags = rt::kObject | rt::kOpaque | rt::kCastsShadow; // (the box: an object)
    render::vulkan::set_rt_light_settings({});
    const double third = 1.0 / std::sqrt(3.0);
    const auto f = [](double value) { return static_cast<float>(value); };
    const rt::ObjectLight key_only{.ambient = {},
                                   .key = {1.0F, 1.0F, 1.0F},
                                   .key_direction = {f(-third), f(-third), f(-third)},
                                   .linear = true};
    const rt::ObjectLight indirect_only{.ambient = {1.0F, 1.0F, 1.0F}, .linear = true};
    constexpr float kReach = 40.0F;
    constexpr unsigned kRays = 16;
    std::array<std::vector<uint8_t>, 3> shots;
    bool ok = true;
    for (std::size_t at = 0; at < shots.size() && ok; ++at) {
        if (at == 0) {
            render::vulkan::set_rt_ao_settings({});
        } else {
            render::vulkan::set_rt_ao_settings({.on = true, .radius = kReach, .rays = kRays, .denoise = false});
        }
        Targets targets;
        ok = make_targets(gpu, 0, &targets);
        const rt::ObjectLight* light = at == 2 ? &indirect_only : &key_only;
        ok = ok && draw_frame(gpu, targets, scene, {}, 1, false, light) == 0 &&
             draw_frame(gpu, targets, scene, {}, 2, false, light) == 0 && read_colour(gpu, targets, &core::at(shots, at));
        release_targets(gpu, targets);
    }
    render::vulkan::set_rt_ao_settings({});
    tally->check(ok, "three frames drawn and read (occlusion off; on with the key light alone; on with the indirect alone)");
    if (!ok) {
        return;
    }
    const View view = view_from(kEye);
    const Vec3 toward{third, third, third};
    const uint32_t kBoxDrawn = core::at(kScene, 1).drawn;
    int lit_faces = 0;
    int changed_direct = 0;
    int darkened_indirect = 0;
    for (int y = 0; y < kTargetHeight; ++y) {
        for (int x = 0; x < kTargetWidth; ++x) {
            const Seen here = seen_at(view, x + 0.5, y + 0.5);
            if (here.solid != 2 || dot(here.normal, toward) < 0.3) {
                continue;
            }
            const Rgb off = pixel_at(core::at(shots, 0), x, y);
            // (the box's own drawn colour there: not a pixel of its edge the rasteriser gave the floor)
            const Rgb box = {static_cast<double>((kBoxDrawn >> 16) & 0xFFU) / kByteRange,
                             static_cast<double>((kBoxDrawn >> 8) & 0xFFU) / kByteRange,
                             static_cast<double>(kBoxDrawn & 0xFFU) / kByteRange};
            if (std::abs(core::at(off, 0) - core::at(box, 0)) > 1.5 / kByteRange ||
                std::abs(core::at(off, 2) - core::at(box, 2)) > 1.5 / kByteRange) {
                continue;
            }
            ++lit_faces;
            const Rgb direct = pixel_at(core::at(shots, 1), x, y);
            const Rgb indirect = pixel_at(core::at(shots, 2), x, y);
            constexpr double kStep = 1.5 / kByteRange;
            bool same = true;
            bool darker = false;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                same = same && std::abs(core::at(direct, ch) - core::at(off, ch)) <= kStep;
                darker = darker || core::at(indirect, ch) < core::at(off, ch) - kStep;
            }
            changed_direct += same ? 0 : 1;
            darkened_indirect += darker ? 1 : 0;
        }
    }
    tally->check(lit_faces > 500 && changed_direct == 0 && darkened_indirect > 100,
                 text::format("the box's faces toward its key light: %d pixels - lit by the key alone %d changed by the "
                              "occlusion (0); lit by the indirect alone %d darkened",
                              lit_faces, changed_direct, darkened_indirect));
}

void run_many(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    constexpr int kSide = 7;
    constexpr double kSpacing = 45.0;
    constexpr double kMiddle = 3.0;
    constexpr double kHeight = 40.0;
    constexpr double kReach = 300.0;
    text::print("many lamps (%d point lights over the floor):\n", kSide * kSide);
    render::vulkan::RtLightSettings settings = settings_for(true, 4);
    settings.max_lights = kSide * kSide;
    render::vulkan::set_rt_light_settings(settings);
    rt::set_level_emitters({});
    std::vector<rt::Light> points;
    std::vector<Lamp> lamps;
    for (int i = 0; i < kSide * kSide; ++i) {
        const Vec3 at{((i % kSide) - kMiddle) * kSpacing, kHeight, ((i / kSide) - kMiddle) * kSpacing};
        points.push_back({.kind = rt::Light::Kind::kPoint, .colour = {1.0F, 0.9F, 0.7F}, .position = floats(at),
                          .radius = static_cast<float>(kReach)});
        lamps.push_back(point_lamp(at, {1.0, 0.9, 0.7}, kReach));
    }
    uint64_t passes = 0;
    std::vector<uint8_t> texels;
    const Compared got = run_case(gpu, meshes, 0, points, lamps, 4, &passes, &texels);
    tally->check(passes == 1 && got.clear_cut > 1000 && got.wrong == 0,
                 text::format("%d clear-cut pixels as the processor's, %d wrong (worst %.2f of 255)", got.clear_cut,
                              got.wrong, got.worst));
    // the floor's brightest raw sum (the reference's)
    const View view = view_from(kEye);
    double most_raw = 0.0;
    int white = 0;
    int floor = 0;
    for (int y = 0; y < kRows && !texels.empty(); ++y) {
        for (int x = 0; x < kColumns; ++x) {
            const Seen seen = seen_at(view, x, y);
            if (seen.solid != 1 || y_of(seen.normal) < 0.5) {
                continue;
            }
            most_raw = std::max(most_raw, answer_at(seen, lamps, 4).raw);
        }
    }
    tally->check(most_raw > 1.0,
                 text::format("their summed light reaches past 1 (%.2f) - drawn as it is, no cap", most_raw));
    // at the default strength (rt_lights_strength): no floor pixel burnt white
    settings.strength = render::vulkan::kRtLightsStrength;
    render::vulkan::set_rt_light_settings(settings);
    Targets targets;
    if (make_targets(gpu, 0, &targets)) {
        passes = draw_frame(gpu, targets, meshes, points, 1);
        if (!read_colour(gpu, targets, &texels)) {
            texels.clear();
        }
    }
    release_targets(gpu, targets);
    for (int y = 0; y < kRows && !texels.empty(); ++y) {
        for (int x = 0; x < kColumns; ++x) {
            const Seen seen = seen_at(view, x, y);
            if (seen.solid != 1 || y_of(seen.normal) < 0.5) {
                continue;
            }
            ++floor;
            const Rgb got_colour = pixel_at(texels, x, y);
            white += std::ranges::any_of(got_colour, [](double c) { return c * kByteRange >= 250.0; }) ? 1 : 0;
        }
    }
    // (lighting round A: no knee - 49 lamps this close light the floor past white on an 8-bit target, as their data
    // says; the HDR tone map is what compresses it. Reported, not judged.)
    tally->check(passes == 1 && floor > 1000,
                 text::format("at the default strength (%.2f) the floor drawn: %d of %d pixels at 250 or more (no cap)",
                              static_cast<double>(render::vulkan::kRtLightsStrength), white, floor));
}

// --perf: frames with kPerfLamps lamps over the floor (all in view), the pass's own timing line (vulkan_rt_lights.cpp:
// every 600 passes) printed through the log.
void run_perf(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    constexpr int kPerfFrames = 700; // (some timings are lost when their frame hasn't finished: 600 measured)
    constexpr int kPerfLamps = 64;
    constexpr int kPerfSide = 8;
    constexpr double kPerfSpacing = 36.0;
    constexpr double kPerfMiddle = 3.5;
    text::print("timing: %d frames, %d lamps in view, 4 traced a pixel (%ux%u):\n", kPerfFrames, kPerfLamps,
                kTargetWidth, kTargetHeight);
    render::vulkan::RtLightSettings settings = settings_for(true, 4);
    settings.max_lights = kPerfLamps;
    render::vulkan::set_rt_light_settings(settings);
    std::vector<rt::Light> points;
    for (int i = 0; i < kPerfLamps; ++i) {
        const double x = ((i % kPerfSide) - kPerfMiddle) * kPerfSpacing;
        const double z = ((i / kPerfSide) - kPerfMiddle) * kPerfSpacing;
        points.push_back({.kind = rt::Light::Kind::kPoint,
                          .colour = {0.5F, 0.45F, 0.35F},
                          .position = {static_cast<float>(x), 35.0F, static_cast<float>(z)},
                          .radius = 250.0F});
    }
    Targets targets;
    uint64_t passes = 0;
    if (make_targets(gpu, 0, &targets)) {
        for (int frame = 0; frame < kPerfFrames; ++frame) {
            passes += draw_frame(gpu, targets, meshes, points, static_cast<uint64_t>(frame) + 1);
        }
    }
    release_targets(gpu, targets);
    tally->check(passes == kPerfFrames, text::format("%llu passes timed", static_cast<unsigned long long>(passes)));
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
    render::vulkan::set_context_options({.validation = options.validation,
                                         .device_index = options.device,
                                         .on_message = print_line,
                                         .ray_tracing = true,
                                         // (round OM) no opacity micromaps: the cut-out box is drawn solid in the
                                         // raster while its texels are alpha 0 for the rays (a fixture: the game's
                                         // raster discards them too) - a micromap rightly drops it for every ray, the
                                         // "everything solid" ones too (vulkan_rt_micromaps.h; rt_check covers them)
                                         .opacity_micromaps = false},
                                        window);
    // (on before the device: its depth surfaces are made samplable)
    render::vulkan::set_rt_light_settings(settings_for(true, 4));
    render::GpuContext& context = render::vulkan::gpu_context();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return Opened::kNoDevice;
    }
    const render::vulkan::Backend& state = render::vulkan::backend();
    text::print("validation layer: %s\n",
                state.context.validation_on() ? "on" : "off (not installed, or not asked for)");
    context.configure({.width = kWindowWidth,
                       .height = kWindowHeight,
                       .windowed = true,
                       .vsync = true,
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
        text::print("this device has no ray queries (VK_KHR_acceleration_structure + VK_KHR_ray_query) - nothing to "
                    "check\n");
        context.shutdown();
        return Opened::kNoRayQueries;
    }
    return Opened::kYes;
}

// (round CPU2) The depth prepass and the shading recorded in parallel (secondary command buffers - emit_draws) draw the
// same picture as recorded one by one: a view of overlapping tiles (its order shows) drawn one by one, in parallel, one by
// one, in parallel - each byte the same. Last of the check's cases (its frames change no other case's).
void run_parallel_recording(render::Gpu& gpu, std::span<const SceneMesh> meshes, Tally* tally)
{
    text::print("round CPU2 - the views' draws recorded in parallel:\n");
    const Vec3 toward = normalised({core::at(kStreamSun, 0), core::at(kStreamSun, 1), core::at(kStreamSun, 2)});
    const std::array<float, 3> toward_sun = floats(toward);
    rt::set_sun_override(&toward_sun);
    render::vulkan::set_rt_light_settings({});
    render::vulkan::RtShadowSettings shadows;
    shadows.on = true;
    shadows.rays = 1;
    render::vulkan::set_rt_shadow_settings(shadows);
    render::vulkan::set_hdr_settings({.on = true});
    const bool hdr_before = rt::hdr_colour();
    rt::set_hdr_colour(true);
    rt::set_cel_world({.relit = true, .sun = {1.0F, 1.0F, 1.0F}, .toward = toward_sun});
    rt::DayLight day;
    day.on = true;
    day.light = {core::at(toward_sun, 0), core::at(toward_sun, 1), core::at(toward_sun, 2)};
    day.sun = day.light;
    day.sun_light = {1.0F, 1.0F, 1.0F};
    day.sky_light = {core::at(toward_sun, 1), core::at(toward_sun, 1), core::at(toward_sun, 1)};
    rt::set_day_light(day);
    const render::GpuSurfaceDesc colour{.width = kTargetWidth,
                                        .height = kTargetHeight,
                                        .format = value::kFormatA16B16G16R16F,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = true};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    Targets targets;
    bool ok = gpu.create_render_target(colour, &targets.colour) == value::kResultOk &&
              gpu.create_depth_surface(depth, &targets.depth) == value::kResultOk;
    uint64_t frame = 1;
    for (int pass = 0; ok && pass < 2; ++pass) { // (the TLAS of the frame before built, as run_per_surface's)
        std::vector<uint8_t> warm;
        ok = draw_per_surface(gpu, targets, meshes, false, Over::kNothing, frame++, &warm);
    }
    {
        std::array<std::vector<uint8_t>, 4> tiles;
        std::array<uint64_t, 4> recorded{};
        for (std::size_t i = 0; ok && i < tiles.size(); ++i) {
            {
                render::vulkan::Backend& state = render::vulkan::backend();
                const std::scoped_lock lock(state.mutex);
                render::vulkan::set_parallel_recording(i % 2 == 1);
            }
            const uint64_t before_tiles = render::vulkan::parallel_recorded_draws();
            ok = draw_per_surface(gpu, targets, meshes, false, Over::kTiles, frame, &core::at(tiles, i));
            core::at(recorded, i) = render::vulkan::parallel_recorded_draws() - before_tiles;
        }
        {
            render::vulkan::Backend& state = render::vulkan::backend();
            const std::scoped_lock lock(state.mutex);
            render::vulkan::set_parallel_recording(true);
        }
        ++frame;
        const auto differing = [&tiles](std::size_t a, std::size_t b) {
            std::size_t count = 0;
            for (std::size_t k = 0; k < core::at(tiles, a).size() && k < core::at(tiles, b).size(); k += 8) {
                count += std::memcmp(core::at(tiles, a).data() + k, core::at(tiles, b).data() + k, 8) != 0 ? 1 : 0;
            }
            return count + (core::at(tiles, a).size() != core::at(tiles, b).size() ? 1 : 0);
        };
        tally->check(ok && core::at(recorded, 0) == 0 && core::at(recorded, 2) == 0 &&
                         core::at(recorded, 1) >= 2U * kTileSide * kTileSide && core::at(recorded, 3) == core::at(recorded, 1),
                     text::format("the tiles' depth and shading recorded in parallel: %llu / %llu draws (one by one: %llu / %llu)",
                                  static_cast<unsigned long long>(core::at(recorded, 1)),
                                  static_cast<unsigned long long>(core::at(recorded, 3)),
                                  static_cast<unsigned long long>(core::at(recorded, 0)),
                                  static_cast<unsigned long long>(core::at(recorded, 2))));
        const std::size_t again = differing(0, 2);
        const std::size_t first = differing(0, 1);
        const std::size_t second = differing(2, 3);
        tally->check(ok && again == 0 && first == 0 && second == 0,
                     text::format("the tiles in parallel as one by one: %zu and %zu pixels differ (one by one twice: %zu)",
                                  first, second, again));
    }
    // (round CACHED) The draws' cached translations (prepare_draw): the same view drawn with every draw translated afresh,
    // with the translations kept (the first time made - its 256 tiles alike reuse the first's - then all reused), and
    // checked (each draw that would reuse one prepared both ways) - each byte the same, no draw prepared differently.
    if (ok) {
        std::array<std::vector<uint8_t>, 4> views;
        constexpr std::array<render::vulkan::DrawCacheMode, 4> kModes{
            render::vulkan::DrawCacheMode::kOff, render::vulkan::DrawCacheMode::kOn, render::vulkan::DrawCacheMode::kOn,
            render::vulkan::DrawCacheMode::kCheck};
        std::array<render::vulkan::DrawCacheStats, 4> stats{};
        for (std::size_t i = 0; ok && i < views.size(); ++i) {
            const render::vulkan::DrawCacheStats before = render::vulkan::draw_cache_stats();
            {
                render::vulkan::Backend& state = render::vulkan::backend();
                const std::scoped_lock lock(state.mutex);
                render::vulkan::set_draw_cache(core::at(kModes, i));
                if (i == 1) {
                    render::vulkan::forget_draw_translations(); // (made again from the first of its draws)
                }
            }
            ok = draw_per_surface(gpu, targets, meshes, false, Over::kTiles, frame, &core::at(views, i));
            const render::vulkan::DrawCacheStats after = render::vulkan::draw_cache_stats();
            core::at(stats, i) = {.reused = after.reused - before.reused,
                                  .made = after.made - before.made,
                                  .checked = after.checked - before.checked,
                                  .differing = after.differing - before.differing};
        }
        {
            render::vulkan::Backend& state = render::vulkan::backend();
            const std::scoped_lock lock(state.mutex);
            render::vulkan::set_draw_cache(render::vulkan::DrawCacheMode::kOn);
        }
        ++frame;
        std::array<std::size_t, 3> differing{};
        for (std::size_t i = 1; i < views.size(); ++i) {
            const std::vector<uint8_t>& a = views.front();
            const std::vector<uint8_t>& b = core::at(views, i);
            std::size_t count = a.size() != b.size() ? 1 : 0;
            for (std::size_t k = 0; k + 8 <= a.size() && k + 8 <= b.size(); k += 8) {
                count += std::memcmp(a.data() + k, b.data() + k, 8) != 0 ? 1 : 0;
            }
            core::at(differing, i - 1) = count;
        }
        const render::vulkan::DrawCacheStats& off = core::at(stats, 0);
        const render::vulkan::DrawCacheStats& first = core::at(stats, 1);
        const render::vulkan::DrawCacheStats& second = core::at(stats, 2);
        const render::vulkan::DrawCacheStats& checked = core::at(stats, 3);
        tally->check(ok && off.reused == 0 && off.made == 0 && first.made > 0 && first.reused >= kTileSide * kTileSide &&
                         second.made == 0 && second.reused == first.reused + first.made && checked.checked == second.reused &&
                         checked.differing == 0,
                     text::format("the tiles' translations: afresh %llu kept; kept %llu, reused %llu; then reused %llu, %llu "
                                  "made; checked %llu, %llu prepared differently",
                                  static_cast<unsigned long long>(off.made), static_cast<unsigned long long>(first.made),
                                  static_cast<unsigned long long>(first.reused),
                                  static_cast<unsigned long long>(second.reused),
                                  static_cast<unsigned long long>(second.made),
                                  static_cast<unsigned long long>(checked.checked),
                                  static_cast<unsigned long long>(checked.differing)));
        tally->check(ok && differing == std::array<std::size_t, 3>{},
                     text::format("the tiles with their translations kept as afresh: %zu, %zu and %zu pixels differ "
                                  "(kept, reused, checked)",
                                  std::get<0>(differing), std::get<1>(differing), std::get<2>(differing)));
    }
    // (round PERSIST - round CACHED's coverage) The draw's role is part of its translation's key: the tiles kept (prepared
    // to be shaded per surface) and then drawn again as they come, every other term of their keys the same - each role
    // its own translation, never the other's (kCheck: none prepared differently; the picture as afresh).
    if (ok) {
        std::array<std::vector<uint8_t>, 4> views;
        constexpr std::array<render::vulkan::DrawCacheMode, 4> kModes{
            render::vulkan::DrawCacheMode::kOff, render::vulkan::DrawCacheMode::kOn, render::vulkan::DrawCacheMode::kOn,
            render::vulkan::DrawCacheMode::kCheck};
        std::array<render::vulkan::DrawCacheStats, 4> stats{};
        for (std::size_t i = 0; ok && i < views.size(); ++i) {
            const render::vulkan::DrawCacheStats before = render::vulkan::draw_cache_stats();
            {
                render::vulkan::Backend& state = render::vulkan::backend();
                const std::scoped_lock lock(state.mutex);
                render::vulkan::set_draw_cache(core::at(kModes, i));
                if (i == 1) {
                    render::vulkan::forget_draw_translations();
                }
            }
            ok = draw_per_surface(gpu, targets, meshes, false, Over::kTilesAgain, frame, &core::at(views, i));
            const render::vulkan::DrawCacheStats after = render::vulkan::draw_cache_stats();
            core::at(stats, i) = {.reused = after.reused - before.reused,
                                  .made = after.made - before.made,
                                  .checked = after.checked - before.checked,
                                  .differing = after.differing - before.differing};
        }
        {
            render::vulkan::Backend& state = render::vulkan::backend();
            const std::scoped_lock lock(state.mutex);
            render::vulkan::set_draw_cache(render::vulkan::DrawCacheMode::kOn);
        }
        ++frame;
        std::size_t differing = 0;
        for (std::size_t i = 1; i < views.size(); ++i) {
            const std::vector<uint8_t>& a = views.front();
            const std::vector<uint8_t>& b = core::at(views, i);
            differing += a.size() != b.size() ? 1 : 0;
            for (std::size_t k = 0; k + 8 <= a.size() && k + 8 <= b.size(); k += 8) {
                differing += std::memcmp(a.data() + k, b.data() + k, 8) != 0 ? 1 : 0;
            }
        }
        // (the translations made from fresh: the kept tiles' and, under its own role, theirs as they come)
        const render::vulkan::DrawCacheStats& first = core::at(stats, 1);
        const render::vulkan::DrawCacheStats& checked = core::at(stats, 3);
        tally->check(ok && first.made >= 2 && checked.checked > 0 && checked.differing == 0 && differing == 0,
                     text::format("one block in two roles (kept, then as it comes): %llu translations made, %llu "
                                  "reused; checked %llu, %llu prepared differently; %zu pixels differ from afresh",
                                  static_cast<unsigned long long>(first.made),
                                  static_cast<unsigned long long>(first.reused),
                                  static_cast<unsigned long long>(checked.checked),
                                  static_cast<unsigned long long>(checked.differing), differing));
    }
    // (round EQUAL - the full depth prepass and an EQUAL-tested base pass, vulkan_surface_light.h LaidDepthMode) Each
    // scene shaded over the cleared depth (kOff), over its laid depth (kOn) and both ways compared on the device's
    // copies (kCheck): the colour and Ray Reconstruction's guides byte for byte the same - the floor's blended first
    // pass before and after the box, glass, a glow, a lit glow, a blended surface that writes depth by its coverage
    // (high and low), a lit pane, the overlapping tiles (the last drawn shows) -, and a view whose depth a draw not
    // kept wrote first (kUnkept) shaded over the cleared depth by the rule.
    if (ok) {
        text::print("round EQUAL - the shading over its prepass's depth (EQUAL, no depth write, tested early):\n");
        struct Scene {
            Over over;
            bool floor_first;
            const char* name;
        };
        constexpr std::array<Scene, 12> kScenes{
            {{.over = Over::kNothing, .floor_first = true, .name = "the floor first"},
             {.over = Over::kNothing, .floor_first = false, .name = "the box first"},
             {.over = Over::kGlass, .floor_first = false, .name = "glass"},
             {.over = Over::kGlow, .floor_first = false, .name = "a glow"},
             {.over = Over::kLitGlow, .floor_first = false, .name = "a lit glow"},
             {.over = Over::kCoverHigh, .floor_first = false, .name = "a blended surface writing depth (0.75)"},
             {.over = Over::kCoverLow, .floor_first = false, .name = "a blended surface writing depth (0.25)"},
             {.over = Over::kLitPane, .floor_first = false, .name = "a lit pane"},
             {.over = Over::kTiles, .floor_first = false, .name = "the overlapping tiles"},
             {.over = Over::kUnkept, .floor_first = true, .name = "a draw not kept into the view's depth"},
             {.over = Over::kWrittenGlowBetween, .floor_first = true, .name = "a glow writing depth before the box"},
             {.over = Over::kWrittenGlowLast, .floor_first = true, .name = "a glow writing depth after the world"}}};
        constexpr std::array<render::vulkan::LaidDepthMode, 3> kModes{render::vulkan::LaidDepthMode::kOff,
                                                                      render::vulkan::LaidDepthMode::kOn,
                                                                      render::vulkan::LaidDepthMode::kCheck};
        {
            render::vulkan::Backend& state = render::vulkan::backend();
            const std::scoped_lock lock(state.mutex);
            render::vulkan::set_surface_light_guides_forced(true);
        }
        for (const Scene& scene : kScenes) {
            std::array<std::vector<uint8_t>, kModes.size()> shots;
            std::array<std::vector<uint8_t>, kModes.size()> guides;
            std::array<render::vulkan::LaidDepthStats, kModes.size()> stats{};
            for (std::size_t i = 0; ok && i < kModes.size(); ++i) {
                render::vulkan::LaidDepthStats before;
                {
                    render::vulkan::Backend& state = render::vulkan::backend();
                    const std::scoped_lock lock(state.mutex);
                    render::vulkan::set_laid_depth(core::at(kModes, i));
                    before = render::vulkan::laid_depth_stats(state);
                }
                ok = draw_per_surface(gpu, targets, meshes, scene.floor_first, scene.over, frame++, &core::at(shots, i),
                                      &core::at(guides, i));
                render::vulkan::Backend& state = render::vulkan::backend();
                const std::scoped_lock lock(state.mutex);
                const render::vulkan::LaidDepthStats after = render::vulkan::laid_depth_stats(state);
                core::at(stats, i) = {.laid = after.laid - before.laid,
                                      .cleared = after.cleared - before.cleared,
                                      .fallback = after.fallback - before.fallback,
                                      .checked = after.checked - before.checked,
                                      .colour_differing = after.colour_differing - before.colour_differing,
                                      .guides_differing = after.guides_differing - before.guides_differing};
            }
            const auto differing = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, std::size_t texel) {
                std::size_t count = a.size() != b.size() ? 1 : 0;
                for (std::size_t k = 0; k + texel <= a.size() && k + texel <= b.size(); k += texel) {
                    count += std::memcmp(std::span(a).subspan(k, texel).data(), std::span(b).subspan(k, texel).data(),
                                         texel) != 0
                                 ? 1
                                 : 0;
                }
                return count;
            };
            constexpr std::size_t kColourTexel = 8;  // (RGBA16F)
            constexpr std::size_t kGuidesTexel = 16; // (RGBA32UI)
            const std::size_t colour_on = differing(shots.front(), core::at(shots, 1), kColourTexel);
            const std::size_t colour_check = differing(shots.front(), core::at(shots, 2), kColourTexel);
            const std::size_t guides_on = differing(guides.front(), core::at(guides, 1), kGuidesTexel);
            const render::vulkan::LaidDepthStats& off = stats.front();
            const render::vulkan::LaidDepthStats& on = core::at(stats, 1);
            const render::vulkan::LaidDepthStats& checked = core::at(stats, 2);
            // (kUnkept: shaded over the cleared depth by the rule - nothing checked; the others over the laid depth -
            // with the written glows, the draws before the first glow over the depth laid before it, the rest as over a
            // cleared depth)
            const bool unkept = scene.over == Over::kUnkept;
            const bool ways = off.laid == 0 && off.cleared > 0 && off.fallback == 0 &&
                              (unkept ? on.laid == 0 && on.fallback > 0 && checked.checked == 0
                                      : on.laid > 0 && on.fallback == 0 && checked.checked > 0);
            // (the guides are told, not held to it: image stores - where several fragments store into one pixel, their
            // order is the device's, run to run over the cleared depth too: two cleared-depth frames of the tiles
            // differ in ~23 000 guides, of the floor's edges in ~25)
            tally->check(
                ok && ways && colour_on == 0 && colour_check == 0 && checked.colour_differing == 0,
                text::format("%s: over the laid depth %llu views (%llu fallen back), %zu pixels differ from the "
                             "cleared depth's (guides %zu); checked %llu views on the device: %llu colour or "
                             "motion pixels differ (guides %llu)",
                             scene.name, static_cast<unsigned long long>(on.laid),
                             static_cast<unsigned long long>(on.fallback), colour_on, guides_on,
                             static_cast<unsigned long long>(checked.checked),
                             static_cast<unsigned long long>(checked.colour_differing),
                             static_cast<unsigned long long>(checked.guides_differing)));
        }
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::set_laid_depth(render::vulkan::LaidDepthMode::kOn);
        render::vulkan::set_surface_light_guides_forced(false);
    }
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
    rt::set_day_light({});
    rt::set_cel_world({});
    render::vulkan::set_hdr_settings({});
    rt::set_hdr_colour(hdr_before);
    render::vulkan::set_rt_shadow_settings({});
    rt::set_sun_override(nullptr);
}

int run(const Options& options, SDL_Window* window, Tally* tally)
{
    const Opened opened = open_device(options, window);
    if (opened == Opened::kNoRayQueries) {
        return 2;
    }
    if (opened == Opened::kNoDevice) {
        return render::vulkan::loader_version() == 0 ? 2 : 1;
    }
    render::Gpu& gpu = render::vulkan::gpu();
    std::array<SceneMesh, kScene.size()> meshes{};
    bool made = true;
    for (std::size_t i = 0; i < kScene.size(); ++i) {
        made = made && make_solid(gpu, core::at(kScene, i), &core::at(meshes, i));
    }
    render::GpuTexture* red_texture = nullptr;
    rt::MaterialId red = 0;
    made = made && make_red_material(gpu, &red_texture, &red);
    tally->check(made, "the scene made (a floor, a box, their materials, the red glow's)");
    if (made) {
        constexpr uint32_t kFourSamples = 4;
        run_point(gpu, meshes, 0, tally);
        run_point(gpu, meshes, kFourSamples, tally);
        run_emitter(gpu, meshes, red, tally);
        run_two(gpu, meshes, tally);
        run_strip(gpu, meshes, tally, false); // (round SHEETS)
        run_strip(gpu, meshes, tally, true);  // (round PANES)
        run_cutout(gpu, meshes, tally); // (added for the cut-outs)
        run_blended(gpu, meshes, tally); // (round PT-B: blended surfaces in every ray)
        run_off(gpu, meshes, tally);
        run_time_of_day(gpu, meshes, tally); // (added by the time of day)
        run_many(gpu, meshes, tally);        // (added for the washed-out streets)
        run_ao_direct(gpu, meshes, tally);    // (round O)
        run_per_surface(gpu, meshes, tally);  // (round V)
        run_fog_lamp(gpu, meshes, tally);     // (added by the volumetric light)
        run_fog_lamp_night(gpu, meshes, tally); // (added by the street air)
        run_fog_noise(gpu, meshes, tally);      // (round NK)
        run_parallel_recording(gpu, meshes, tally); // (round CPU2)
        if (options.perf) {
            run_perf(gpu, meshes, tally);
        }
    }
    for (SceneMesh& mesh : meshes) {
        release_solid(gpu, &mesh);
    }
    if (red != 0) {
        rt::ray_tracing()->remove_material(red);
    }
    if (red_texture != nullptr) {
        gpu.release_texture(red_texture);
    }
    render::vulkan::set_rt_light_settings({});
    rt::set_level_emitters({});
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::finish_work(state);
    }
    render::vulkan::gpu_context().shutdown();
    return -1;
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    set_log_listener(print_log_line);
    const Options options = read_options(std::span(argv, static_cast<size_t>(argc)));
    // (round DENOISE) the light as ReSTIR and the passes make it: these cases measure the light itself, not a denoiser's
    // temporal response (check_denoiser turns ours on for its own case)
    render::vulkan::set_denoise_mode(render::vulkan::DenoiseMode::kOff);
    text::print("thug2_vulkan_rt_lights_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
    Tally tally;
    check_sources(&tally);
    check_shapes(&tally); // (lighting round A2)
    check_light_cards(&tally); // (round light cards)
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
    SDL_Window* window = SDL_CreateWindow("thug2 Vulkan ray-traced lights check", kWindowWidth, kWindowHeight,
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
        result = run(options, window, &tally);
    } catch (const std::exception& error) {
        text::print("the check stopped: %s\n", error.what());
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (result >= 0) {
        return result;
    }
    tally.check(validation_messages() == 0, text::format("validation messages: %d", validation_messages()));
    text::print("%d checks passed, %d failed\n", tally.passed, tally.failed);
    return tally.failed == 0 ? 0 : 1;
}
