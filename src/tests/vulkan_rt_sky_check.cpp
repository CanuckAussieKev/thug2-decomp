// NOT ORIGINAL - thug2_vulkan_rt_sky_check.exe: the Vulkan Gpu's sky (gpu_vulkan/vulkan_rt_sky_pass.h, vulkan_rt_sky.h,
// vulkan_rt_clouds.h; engine/gfx/rt_sky.h, rt_sky_match.h, rt_clouds.h) tried on this machine against references worked
// out on the processor.
//
// A ground square and a wall drawn through render::Gpu as render_pc draws a level; rt::sky_view_drawn runs the sky's
// passes through its listener, as draw_viewport does after the sky's backdrop. The sun set by hand (the console's
// `rt sun` override).
//   - The atmosphere's tables: the transmittance table's texels against rt_sky.h's integral (2048 segments), Psi against
//     rt_sky.h's multiple_scattering (the same directions and segments; the sun's transmittance integrated) and the
//     sky-view table (unmatched) against sky_radiance_ms with the processor's own Psi table, at two sun elevations;
//     the multiple scattering brightening the sky; the zenith bluer than the horizon.
//   - The level's sky: a capture made here (a blue sky darkening upward, white cloud blobs, a dark sea below) changes
//     nothing - the sky-view table the model's to the bit with it, the clouds' cover (auto) the weather's for the air
//     (round S2: clear 1 okta, misty 6, rain overcast, an explicit rt_cloud_coverage over them), not the dome's clouds.
//   - The low sun (the atmosphere alone, with ozone): the sun's light reddened; the anti-solar sky paler with the sun
//     10 degrees up than at noon; with it 3 degrees down the Earth's shadow under the Belt of Venus; the clouds toward a
//     10-degree sun warm.
//   - The composite (8-bit and 16-bit float targets): every clear-cut sky pixel the sky-view table toward it, as the
//     game's display-referred colour; every surface pixel unchanged; values above 1 kept only in the float target.
//   - The clouds: the device's noise against rt_clouds.h's texels (sampled), every marched texel against the
//     processor's march of the same ray on the device's noise; after still frames the history steady; a turned camera's
//     history held inside this frame's neighbourhood (no ghost); no NaN anywhere.
//   - rt_sky=0: no pass, no replacement asked of render_pc, the picture unchanged.
//   - The sky-seen step (round REMASTER4; a device with ray queries): nothing drawn, quads registered with the ray tracing -
//     the sky kept behind a one-sided quad's back, behind a blended quad alone and behind a thinly covered one with a back
//     beyond it; no sky at a solid quad's front (a crack of the draws), behind a blended quad with a back beyond it (also
//     with a culled back before it) and at a two-sided quad's back.
//   - --perf: the passes' cost at 1920 x 1080 (their timestamps).
//   thug2_vulkan_rt_sky_check [--device N] [--display N] [--no-validation] [--perf]
// Exit code: 0 when every check passed, 1 when one failed, 2 when this machine has no Vulkan.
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
#include <fstream>
#include <ios>
#include <limits>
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
#include "engine/gfx/rt_clouds.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/wind.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_sky_match.h"
#include "engine/gfx/rt_volume_light.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_rt_clouds.h"
#include "gpu_vulkan/vulkan_rt_sky.h"
#include "gpu_vulkan/vulkan_rt_sky_pass.h"
#include "platform/run_log.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

using render::GpuSurface;
namespace value = render::gpu_value;
namespace vk = render::vulkan;
namespace rt = render::rt;
using Vec3 = std::array<double, 3>;
using Rgb = std::array<double, 3>;

constexpr int kWindowWidth = 320;
constexpr int kWindowHeight = 240;
constexpr uint32_t kTargetWidth = 320;
constexpr uint32_t kTargetHeight = 240;
constexpr uint32_t kPerfWidth = 1920;
constexpr uint32_t kPerfHeight = 1080;
constexpr int kBitsPerByte = 8;
constexpr uint32_t kFvf = 0x042; // XYZ | DIFFUSE
constexpr uint32_t kClearColour = 0xFF6080B0;
constexpr float kNearZ = 2.0F;
constexpr float kFarZ = 4000.0F;
constexpr double kHalfFovTan = 0.57735026918962576; // a 60-degree horizontal field of view
constexpr double kNoHit = std::numeric_limits<double>::infinity();
constexpr std::size_t kPixelBytes = 4;
constexpr std::size_t kHalfPixelBytes = 8;
constexpr double kPerByte = 1.0 / 255.0;
constexpr double kPi = std::numbers::pi;
constexpr double kDegrees = kPi / 180.0;
constexpr double kHalf = 0.5;
constexpr float kHalfF = 0.5F;
constexpr std::array<double, 3> kLuma{0.2126, 0.7152, 0.0722};
constexpr double kParallel = 1e-12;
constexpr double kNinetyNinth = 0.99;
constexpr double kNinetyFifth = 0.95;
constexpr double kByteMax = 255.0;
constexpr uint8_t kOpaqueByte = 255;
constexpr double kTinyLuma = 1e-9;
// the atmosphere's checks: which texels (every n-th), how close
constexpr uint32_t kTransmittanceRowStep = 3;
constexpr uint32_t kTransmittanceColumnStep = 7;
constexpr uint32_t kMultipleStep = 5;
constexpr uint32_t kViewRowStep = 4;
constexpr uint32_t kViewColumnStep = 6;
constexpr uint32_t kSingleViewSteps = 32;
constexpr uint32_t kSingleLightSteps = 16;
constexpr double kMostTransmittanceError99 = 0.004;
constexpr double kMostTransmittanceErrorMean = 0.001;
constexpr double kPsiFloorShare = 0.05; // (Psi compared absolutely under this share of its brightest channel)
constexpr double kMostPsiErrorMean = 0.02;
constexpr double kMostPsiError95 = 0.05;
constexpr double kViewFloor = 0.01;
constexpr double kAboveHorizon = 0.05;
constexpr double kMostViewErrorMean = 0.02;
constexpr double kMostViewError99 = 0.08;
constexpr double kLeastMultipleGain = 1.03;
constexpr double kJustAboveHorizon = 0.03;
// the level's sky's
constexpr uint64_t kPaintedSerial = 101;
// the composite's
constexpr double kFloatFloor = 0.05;
constexpr double kMostFloatError99 = 0.01;
constexpr double kMostByteError99 = 2.5 / kByteMax;
constexpr int kLeastSurfaces = 1000;
// the clouds'
constexpr float kCheckCoverage = 0.7F;
constexpr uint32_t kNoiseSamples = 400;
constexpr int kNoiseSlack = 200; // (one value in this many may be more than a step off)
constexpr int kLeastMarched = 2000;
constexpr int kCloudedShare = 20; // (at least one marched texel in this many with cloud)
constexpr double kCloudy = 0.9;
constexpr double kLightFloor = 0.05;
constexpr double kMostTransmittance95 = 0.02;
constexpr double kMostTransmittanceMean = 0.01;
constexpr double kMostLight95 = 0.05;
constexpr double kMostLightMean = 0.02;
constexpr double kSteadier = 0.3;
constexpr double kTinyChange = 1e-6;
constexpr float kClampSlack = 0.002F;
constexpr int kLeastChecked = 1000;
// the perf run's
constexpr int kPerfFrames = 140;
constexpr int kPerfWarmUp = 20;

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
    bool perf = false;
    std::string pictures;   // --pictures <folder>: the sky's look from a few poses, as .bmp files (no checks)
    float coverage = -1.0F; // --coverage <0 - 1> for the pictures (else a few)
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
        } else if (argument == "--pictures" && has_value) {
            options.pictures = core::at(arguments, ++i);
        } else if (argument == "--coverage" && has_value) {
            options.coverage = static_cast<float>(text::to_double(core::at(arguments, ++i)));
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

// --- maths ------------------------------------------------------------------------------------------------------------

double x_of(const Vec3& v) { return core::at(v, 0); }
double y_of(const Vec3& v) { return core::at(v, 1); }
double z_of(const Vec3& v) { return core::at(v, 2); }
Vec3 normalised(const Vec3& v)
{
    const double length = std::hypot(x_of(v), y_of(v), z_of(v));
    return {x_of(v) / length, y_of(v) / length, z_of(v) / length};
}
double dot(const Vec3& a, const Vec3& b) { return (x_of(a) * x_of(b)) + (y_of(a) * y_of(b)) + (z_of(a) * z_of(b)); }
Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {(y_of(a) * z_of(b)) - (z_of(a) * y_of(b)), (z_of(a) * x_of(b)) - (x_of(a) * z_of(b)),
            (x_of(a) * y_of(b)) - (y_of(a) * x_of(b))};
}
Vec3 step(const Vec3& from, const Vec3& along, double scale)
{
    return {x_of(from) + (x_of(along) * scale), y_of(from) + (y_of(along) * scale), z_of(from) + (z_of(along) * scale)};
}
Vec3 minus(const Vec3& a, const Vec3& b) { return step(a, b, -1.0); }
std::array<float, 3> floats(const Vec3& v)
{
    return {static_cast<float>(x_of(v)), static_cast<float>(y_of(v)), static_cast<float>(z_of(v))};
}
double luma(const Rgb& colour)
{
    return (core::at(kLuma, 0) * core::at(colour, 0)) + (core::at(kLuma, 1) * core::at(colour, 1)) +
           (core::at(kLuma, 2) * core::at(colour, 2));
}

double percentile(std::vector<double> values, double share)
{
    if (values.empty()) {
        return 0.0;
    }
    const auto at = static_cast<std::size_t>(share * static_cast<double>(values.size() - 1));
    std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(at));
    return core::at(values, at);
}
double mean_of(const std::vector<double>& values)
{
    double sum = 0.0;
    for (const double v : values) {
        sum += v;
    }
    return values.empty() ? 0.0 : sum / static_cast<double>(values.size());
}
// relative where it is bright enough, else absolute (against `floor`)
double error_of(double got, double want, double floor)
{
    return std::abs(got - want) / std::max(std::abs(want), floor);
}

// --- the scene ---------------------------------------------------------------------------------------------------------

struct Solid {
    Vec3 low{};
    Vec3 high{};
    uint32_t colour = 0;
};
constexpr double kGroundHalf = 300.0;
const std::array<Solid, 2> kSolids{{
    {.low = {-kGroundHalf, 0.0, -kGroundHalf}, .high = {kGroundHalf, 0.0, kGroundHalf}, .colour = 0xFF909090},
    {.low = {-150.0, 0.0, -2.0}, .high = {150.0, 120.0, 2.0}, .colour = 0xFFA08060},
}};

const Vec3& to_sun()
{
    static const Vec3 kToward = normalised({-0.3, 0.45, -1.0}); // ahead, 23 degrees up
    return kToward;
}
// the sun the frames are drawn with (to_sun but where a check moves it)
Vec3& drawn_sun()
{
    static Vec3 sun = to_sun();
    return sun;
}
constexpr Vec3 kUp{0.0, 1.0, 0.0};

struct Pose {
    Vec3 eye{};
    Vec3 at{};
};
// in front of the wall, looking past its top into the sky (the sun ahead)
constexpr Vec3 kSkyEye{0.0, 60.0, 260.0};
constexpr Vec3 kSkyAt{0.0, 160.0, 0.0};
Pose sky_pose() { return {.eye = kSkyEye, .at = kSkyAt}; }
// the same eye turned 8 degrees to the side
Pose turned_pose()
{
    const double turn = 8.0 * kDegrees;
    const Pose pose = sky_pose();
    const Vec3 way = minus(pose.at, pose.eye);
    return {.eye = pose.eye,
            .at = step(pose.eye,
                       Vec3{(x_of(way) * std::cos(turn)) + (z_of(way) * std::sin(turn)), y_of(way),
                            (-x_of(way) * std::sin(turn)) + (z_of(way) * std::cos(turn))},
                       1.0)};
}

using Corner = std::array<int, 3>;
std::vector<std::array<float, 3>> triangles_of(const Solid& solid)
{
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

double intersect(const Solid& solid, const Vec3& origin, const Vec3& direction)
{
    double enter = 0.0;
    double leave = kNoHit;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double from = core::at(origin, axis);
        const double along = core::at(direction, axis);
        const double low = core::at(solid.low, axis);
        const double high = core::at(solid.high, axis);
        if (std::abs(along) < kParallel) {
            if (from < low || from > high) {
                return kNoHit;
            }
            continue;
        }
        enter = std::max(enter, ((along > 0.0 ? low : high) - from) / along);
        leave = std::min(leave, ((along > 0.0 ? high : low) - from) / along);
        if (enter > leave) {
            return kNoHit;
        }
    }
    return enter <= 0.0 ? kNoHit : enter;
}

struct View {
    Vec3 eye{};
    Vec3 right{};
    Vec3 up{};
    Vec3 back{};
    double half_width = 0.0;
    double half_height = 0.0;
    uint32_t width = 0;
    uint32_t height = 0;
};
View view_from(const Pose& pose, uint32_t width, uint32_t height)
{
    View view;
    view.eye = pose.eye;
    view.back = normalised(minus(pose.eye, pose.at));
    view.right = normalised(cross(kUp, view.back));
    view.up = cross(view.back, view.right);
    view.half_width = kHalfFovTan;
    view.half_height = kHalfFovTan * static_cast<double>(height) / static_cast<double>(width);
    view.width = width;
    view.height = height;
    return view;
}
// A point of the target (whole coordinates: pixel centres).
struct Point {
    double x = 0.0;
    double y = 0.0;
};
// the direction through a point of the target
Vec3 direction_at(const View& view, const Point& at)
{
    const double ndc_x = (at.x / (kHalf * view.width)) - 1.0;
    const double ndc_y = 1.0 - (at.y / (kHalf * view.height));
    return normalised(step(step(step(Vec3{}, view.right, ndc_x * view.half_width), view.up, ndc_y * view.half_height),
                           view.back, -1.0));
}
bool sky_at(const View& view, const Point& at)
{
    const Vec3 way = direction_at(view, at);
    return std::ranges::all_of(kSolids, [&](const Solid& solid) { return intersect(solid, view.eye, way) == kNoHit; });
}
// sky or surface in a whole 3 x 3 neighbourhood
bool clear_cut(const View& view, int x, int y, bool* sky)
{
    *sky = sky_at(view, {.x = static_cast<double>(x), .y = static_cast<double>(y)});
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (sky_at(view, {.x = static_cast<double>(x + dx), .y = static_cast<double>(y + dy)}) != *sky) {
                return false;
            }
        }
    }
    return true;
}

// --- drawing it through the Gpu --------------------------------------------------------------------------------------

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
Matrices matrices_for(const Pose& pose, uint32_t width, uint32_t height)
{
    Matrices out;
    maths::matrix_look_at_rh(out.view, floats(pose.eye), floats(pose.at), floats(kUp));
    const double lens_width = 2.0 * kNearZ * kHalfFovTan;
    const double lens_height = lens_width * static_cast<double>(height) / static_cast<double>(width);
    maths::matrix_perspective_rh(out.projection, static_cast<float>(lens_width), static_cast<float>(lens_height),
                                 kNearZ, kFarZ);
    return out;
}

void draw_scene(render::Gpu& gpu, const Pose& pose, uint32_t width, uint32_t height)
{
    using render::GpuRenderState;
    using render::GpuStageState;
    gpu.set_viewport({.x = 0, .y = 0, .width = width, .height = height, .min_z = 0.0F, .max_z = 1.0F});
    const Matrices matrices = matrices_for(pose, width, height);
    constexpr Matrix kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    gpu.set_transform(render::GpuTransform::kWorld, kIdentity.data());
    gpu.set_transform(render::GpuTransform::kView, matrices.view.data());
    gpu.set_transform(render::GpuTransform::kProjection, matrices.projection.data());
    gpu.set_render_state(GpuRenderState::kZEnable, 1);
    gpu.set_render_state(GpuRenderState::kZWriteEnable, 1);
    gpu.set_render_state(GpuRenderState::kLighting, 0);
    gpu.set_render_state(GpuRenderState::kCullMode, value::kCullNone);
    gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
    gpu.set_vertex_format(kFvf);
    gpu.set_texture(0, nullptr);
    gpu.set_stage_state(0, GpuStageState::kColourOp, value::kOpSelectArg1);
    gpu.set_stage_state(0, GpuStageState::kColourArg1, value::kArgDiffuse);
    gpu.set_stage_state(0, GpuStageState::kAlphaOp, value::kOpSelectArg1);
    gpu.set_stage_state(0, GpuStageState::kAlphaArg1, value::kArgDiffuse);
    std::vector<ColourVertex> vertices;
    for (const Solid& solid : kSolids) {
        for (const std::array<float, 3>& corner : triangles_of(solid)) {
            vertices.push_back({.position = corner, .colour = solid.colour});
        }
    }
    gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(vertices.size() / 3),
                         vertices.data(), sizeof(ColourVertex));
}

rt::ViewDrawn view_drawn(const Pose& pose, uint32_t width, uint32_t height)
{
    const Matrices matrices = matrices_for(pose, width, height);
    rt::ViewDrawn view;
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            core::at(core::at(view.camera.view, row), column) = core::at(matrices.view, (row * 4) + column);
            core::at(core::at(view.camera.projection, row), column) = core::at(matrices.projection, (row * 4) + column);
        }
    }
    view.camera.position = floats(pose.eye);
    view.rect = {0, 0, width, height};
    view.depth_range = {0.0F, 1.0F};
    view.game_seconds = 0.0;
    return view;
}

struct Targets {
    GpuSurface* colour = nullptr;
    GpuSurface* depth = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    bool floats = false;
};
bool make_targets(render::Gpu& gpu, uint32_t width, uint32_t height, bool floats, Targets* out)
{
    out->width = width;
    out->height = height;
    out->floats = floats;
    const render::GpuSurfaceDesc colour{.width = width,
                                        .height = height,
                                        .format = floats ? value::kFormatA16B16G16R16F : value::kFormatX8R8G8B8,
                                        .samples = 0,
                                        .quality = 0,
                                        .lockable_or_discard = true};
    render::GpuSurfaceDesc depth = colour;
    depth.format = value::kFormatD24S8;
    depth.lockable_or_discard = false;
    return gpu.create_render_target(colour, &out->colour) == value::kResultOk &&
           gpu.create_depth_surface(depth, &out->depth) == value::kResultOk;
}
void release_targets(render::Gpu& gpu, const Targets& targets)
{
    gpu.set_render_target(0, nullptr);
    gpu.set_depth_surface(nullptr);
    for (GpuSurface* surface : {targets.colour, targets.depth}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
}

// One frame: the scene, then the sky's listeners (what draw_viewport does after the sky's backdrop). Returns the
// passes recorded.
uint64_t draw_frame(render::Gpu& gpu, const Targets& targets, const Pose& pose)
{
    gpu.begin_scene();
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    gpu.set_viewport({.x = 0, .y = 0, .width = targets.width, .height = targets.height, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, kClearColour, 1.0F, 0);
    draw_scene(gpu, pose, targets.width, targets.height);
    const std::array<float, 3> toward = floats(drawn_sun());
    rt::set_sun_override(&toward);
    const uint64_t before = vk::rt_sky_passes();
    if (rt::sky_replacement().on) {
        rt::sky_view_drawn(view_drawn(pose, targets.width, targets.height));
    }
    const uint64_t passes = vk::rt_sky_passes() - before;
    gpu.end_scene();
    return passes;
}

bool read_colour(const Targets& targets, std::vector<Rgb>* out)
{
    std::vector<uint8_t> bytes;
    const std::size_t pixels = static_cast<std::size_t>(targets.width) * targets.height;
    if (!vk::read_surface(targets.colour, &bytes) ||
        bytes.size() != pixels * (targets.floats ? kHalfPixelBytes : kPixelBytes)) {
        return false;
    }
    out->resize(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        Rgb& colour = core::at(*out, i);
        if (targets.floats) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                uint16_t half = 0;
                std::memcpy(&half, &core::at(bytes, (i * kHalfPixelBytes) + (channel * sizeof(uint16_t))),
                            sizeof(half));
                core::at(colour, channel) = vk::half_to_float(half);
            }
        } else {
            core::at(colour, 0) = core::at(bytes, (i * kPixelBytes) + 2) * kPerByte;
            core::at(colour, 1) = core::at(bytes, (i * kPixelBytes) + 1) * kPerByte;
            core::at(colour, 2) = core::at(bytes, (i * kPixelBytes) + 0) * kPerByte;
        }
    }
    return true;
}

vk::RtSkySettings sky_settings(bool clouds, bool hdr)
{
    vk::RtSkySettings settings;
    settings.on = true;
    settings.clouds = clouds;
    settings.coverage = kCheckCoverage;
    render::wind::set_wind_setting(0.0); // (round W: the clouds drift with the one wind - still air keeps them still)
    settings.quality = 1;
    (void)hdr; // (round F: no per-effect hdr - the frame is linear light)
    return settings;
}

// (round NIGHTSKY: the sky-view image read whole - both tables and the moon's marker row)
bool read_image(vk::AtmosphereTable which, vk::AtmosphereTexels* out)
{
    vk::Backend& state = vk::backend();
    const std::scoped_lock lock(state.mutex);
    return vk::read_atmosphere_table(state, which, out);
}

// A table read back - for the sky-view image its first table, the sun's (round NIGHTSKY)
bool read_table(vk::AtmosphereTable which, vk::AtmosphereTexels* out)
{
    if (!read_image(which, out)) {
        return false;
    }
    if (which == vk::AtmosphereTable::kSkyView) {
        *out = vk::sky_view_table_part(*out, 0);
        return !out->texels.empty();
    }
    return true;
}

int count_not_finite(const std::vector<std::array<float, 4>>& texels)
{
    int count = 0;
    for (const std::array<float, 4>& texel : texels) {
        count += std::ranges::all_of(texel, [](float v) { return std::isfinite(v); }) ? 0 : 1;
    }
    return count;
}

// The sky-view table read bilinearly as the shaders read it (clamped, texel centres at (i + 0.5) / size).
Rgb sky_view_at(const vk::AtmosphereTexels& table, const Vec3& dir, const Vec3& sun)
{
    const double hs = std::hypot(x_of(sun), z_of(sun));
    const double hv = std::hypot(x_of(dir), z_of(dir));
    constexpr double kFlat = 1e-5;
    const double cosine =
        (hs > kFlat && hv > kFlat) ? ((x_of(sun) * x_of(dir)) + (z_of(sun) * z_of(dir))) / (hs * hv) : 1.0;
    const double azimuth = std::acos(std::clamp(cosine, -1.0, 1.0));
    const double elevation = std::asin(std::clamp(y_of(dir), -1.0, 1.0));
    const double u = std::sqrt(azimuth / kPi);
    double sign = 0.0;
    if (elevation != 0.0) {
        sign = elevation < 0.0 ? -1.0 : 1.0;
    }
    const double v = kHalf + (kHalf * sign * std::sqrt(std::abs(elevation) / (kPi / 2.0)));
    const double x = std::clamp((u * table.width) - kHalf, 0.0, table.width - 1.0);
    const double y = std::clamp((v * table.height) - kHalf, 0.0, table.height - 1.0);
    const auto x0 = static_cast<uint32_t>(x);
    const auto y0 = static_cast<uint32_t>(y);
    const uint32_t x1 = std::min(x0 + 1, table.width - 1);
    const uint32_t y1 = std::min(y0 + 1, table.height - 1);
    const double fx = x - x0;
    const double fy = y - y0;
    const auto at = [&table](uint32_t column, uint32_t row) -> const std::array<float, 4>& {
        return core::at(table.texels, (static_cast<std::size_t>(row) * table.width) + column);
    };
    Rgb out{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const double top = (core::at(at(x0, y0), ch) * (1.0 - fx)) + (core::at(at(x1, y0), ch) * fx);
        const double bottom = (core::at(at(x0, y1), ch) * (1.0 - fx)) + (core::at(at(x1, y1), ch) * fx);
        core::at(out, ch) = std::max(0.0, (top * (1.0 - fy)) + (bottom * fy));
    }
    return out;
}

// --- 1. the atmosphere's tables --------------------------------------------------------------------------------------

void run_atmosphere(render::Gpu& gpu, Tally* tally)
{
    text::print("the atmosphere's tables:\n");
    Targets targets;
    tally->check(make_targets(gpu, kTargetWidth, kTargetHeight, false, &targets), "the targets made");
    rt::set_sky_capture({});
    vk::set_rt_sky_settings(sky_settings(false, false));
    tally->check(draw_frame(gpu, targets, sky_pose()) == 1, "a pass with rt_sky=1 (no capture: the model alone)");
    // the transmittance
    vk::AtmosphereTexels transmittance;
    tally->check(read_table(vk::AtmosphereTable::kTransmittance, &transmittance) &&
                     transmittance.width == rt::kTransmittanceWidth && transmittance.height == rt::kTransmittanceHeight,
                 "the transmittance table read back");
    std::vector<double> errors;
    for (uint32_t row = 0; row < transmittance.height; row += kTransmittanceRowStep) {
        for (uint32_t column = 0; column < transmittance.width; column += kTransmittanceColumnStep) {
            const rt::RadiusCosine point = rt::transmittance_lut_point((column + kHalf) / transmittance.width,
                                                                       (row + kHalf) / transmittance.height);
            const rt::Rgb want = rt::transmittance_to_top(point, 2048);
            const std::array<float, 4>& got =
                core::at(transmittance.texels, (static_cast<std::size_t>(row) * transmittance.width) + column);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                errors.push_back(std::abs(core::at(got, channel) - core::at(want, channel)));
            }
        }
    }
    tally->check(percentile(errors, kNinetyNinth) < kMostTransmittanceError99 &&
                     mean_of(errors) < kMostTransmittanceErrorMean,
                 text::format("the transmittance against 2048 segments (%zu values): mean %.5f, 99th percentile %.5f",
                              errors.size(), mean_of(errors), percentile(errors, kNinetyNinth)));
    tally->check(count_not_finite(transmittance.texels) == 0, "no NaN in the transmittance");
    // Psi
    vk::AtmosphereTexels multiple;
    tally->check(read_table(vk::AtmosphereTable::kMultiple, &multiple) && multiple.width == rt::kMultipleWidth,
                 "the multiple-scattering table read back");
    errors.clear();
    for (uint32_t row = 0; row < multiple.height; row += kMultipleStep) {
        for (uint32_t column = 0; column < multiple.width; column += kMultipleStep) {
            const double altitude = (row + kHalf) / multiple.height * (rt::kTopRadius - rt::kGroundRadius);
            const double cos_sun = (((column + kHalf) / multiple.width) * 2.0) - 1.0;
            const rt::Rgb want = rt::multiple_scattering({.altitude = altitude, .cos_sun = cos_sun},
                                                         {.steps = rt::kMultipleSteps, .light = 256});
            const std::array<float, 4>& got =
                core::at(multiple.texels, (static_cast<std::size_t>(row) * multiple.width) + column);
            const double most = std::max({core::at(want, 0), core::at(want, 1), core::at(want, 2)});
            for (std::size_t channel = 0; channel < 3; ++channel) {
                errors.push_back(error_of(core::at(got, channel), core::at(want, channel),
                                          std::max(most * kPsiFloorShare, kTinyLuma)));
            }
        }
    }
    tally->check(mean_of(errors) < kMostPsiErrorMean && percentile(errors, kNinetyFifth) < kMostPsiError95,
                 text::format("Psi against rt_sky.h's integral (%zu values, relative): mean %.4f, 95th percentile %.4f",
                              errors.size(), mean_of(errors), percentile(errors, kNinetyFifth)));
    // the sky-view table at two sun elevations
    text::print("  (the processor's Psi table: a moment)\n");
    const rt::MultipleTable cpu_table = rt::multiple_table({.steps = rt::kMultipleSteps, .light = 64});
    constexpr std::array<double, 2> kSunElevations{10.0, 45.0};
    for (const double elevation_degrees : kSunElevations) {
        const double elevation = elevation_degrees * kDegrees;
        constexpr double kSunX = 0.6; // (the sun's heading: x, z)
        constexpr double kSunZ = -0.8;
        const Vec3 sun{std::cos(elevation) * kSunX, std::sin(elevation), std::cos(elevation) * kSunZ};
        vk::AtmosphereInput input;
        input.sun = floats(sun);
        {
            vk::Backend& state = vk::backend();
            const std::scoped_lock lock(state.mutex);
            vk::update_atmosphere(state, vk::outside_pass(state), input);
        }
        vk::AtmosphereTexels view;
        tally->check(read_table(vk::AtmosphereTable::kSkyView, &view) && view.width == rt::kSkyViewWidth,
                     text::format("the sky-view table (sun %.0f degrees up) read back", elevation_degrees));
        errors.clear();
        double single_sum = 0.0;
        double multiple_sum = 0.0;
        const rt::MultipleTable no_table;
        for (uint32_t row = 0; row < view.height; row += kViewRowStep) {
            for (uint32_t column = 0; column < view.width; column += kViewColumnStep) {
                const rt::Dir dir =
                    rt::sky_view_direction({(column + kHalf) / view.width, (row + kHalf) / view.height});
                constexpr uint32_t kReferenceLight = 256;
                rt::Rgb want = rt::sky_radiance_ms(dir, rt::sun_direction_at(elevation),
                                                   {.view = rt::kSkyViewSteps, .light = kReferenceLight}, cpu_table);
                if (core::at(dir, 1) < 0.0) {
                    // below the horizon: the horizon's haze in that azimuth giving way to the model's ground
                    const double across = std::hypot(core::at(dir, 0), core::at(dir, 2));
                    const double flat = std::cos(vk::kHazeElevation) / std::max(across, kParallel);
                    const rt::Dir level{core::at(dir, 0) * flat, std::sin(vk::kHazeElevation), core::at(dir, 2) * flat};
                    const rt::Rgb haze =
                        rt::sky_radiance_ms(level, rt::sun_direction_at(elevation),
                                            {.view = rt::kSkyViewSteps, .light = kReferenceLight}, cpu_table);
                    const double below = std::clamp(-std::asin(core::at(dir, 1)) / vk::kBelowFade, 0.0, 1.0);
                    const double share = vk::kBelowShare * below * below * (3.0 - (2.0 * below));
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        core::at(want, channel) =
                            core::at(haze, channel) + ((core::at(want, channel) - core::at(haze, channel)) * share);
                    }
                }
                const std::array<float, 4>& got =
                    core::at(view.texels, (static_cast<std::size_t>(row) * view.width) + column);
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    const double exposed = core::at(want, channel) * rt::sky_exposure();
                    errors.push_back(error_of(core::at(got, channel), exposed, kViewFloor));
                }
                if (core::at(dir, 1) > kAboveHorizon) {
                    single_sum += luma(rt::sky_radiance(dir, rt::sun_direction_at(elevation),
                                                        {.view = kSingleViewSteps, .light = kSingleLightSteps}));
                    multiple_sum += luma(want);
                }
            }
        }
        tally->check(
            mean_of(errors) < kMostViewErrorMean && percentile(errors, kNinetyNinth) < kMostViewError99,
            text::format("  the sky-view table against sky_radiance_ms (%zu values): mean %.4f, 99th percentile %.4f",
                         errors.size(), mean_of(errors), percentile(errors, kNinetyNinth)));
        tally->check(
            multiple_sum > single_sum * kLeastMultipleGain,
            text::format("  the light scattered more than once brightens the sky (x %.3f)", multiple_sum / single_sum));
        const Rgb zenith = sky_view_at(view, {0.0, 1.0, 0.0}, sun);
        const Rgb horizon = sky_view_at(view, normalised({-x_of(sun), kJustAboveHorizon, -z_of(sun)}), sun);
        tally->check(core::at(zenith, 2) / std::max(luma(zenith), kTinyLuma) >
                         core::at(horizon, 2) / std::max(luma(horizon), kTinyLuma),
                     "  the zenith bluer than the horizon (away from the sun)");
        tally->check(count_not_finite(view.texels) == 0, "  no NaN in the sky-view table");
    }
    release_targets(gpu, targets);
}

// --- (added by the time of day) the sky at the clock's times ------------------------------------------------------------

// The sky-view table against the processor's (sky_radiance_ms, the below-horizon blend, and the night's light added as
// the shader adds it) with the sun `elevation` radians up and `night` overhead: each value's relative error.
// (round NIGHTSKY: `scale` the source's light per channel - 1 for the sun, the moon's light at the top x the exposure for
// the moon's table)
std::vector<double> view_errors(const vk::AtmosphereTexels& view, double elevation, const std::array<float, 3>& night,
                                const rt::MultipleTable& cpu_table, const Rgb& scale = {1.0, 1.0, 1.0})
{
    std::vector<double> errors;
    constexpr uint32_t kReferenceLight = 256;
    const rt::Dir sun = rt::sun_direction_at(elevation);
    for (uint32_t row = 0; row < view.height; row += kViewRowStep) {
        for (uint32_t column = 0; column < view.width; column += kViewColumnStep) {
            const rt::Dir dir = rt::sky_view_direction({(column + kHalf) / view.width, (row + kHalf) / view.height});
            rt::Rgb want =
                rt::sky_radiance_ms(dir, sun, {.view = rt::kSkyViewSteps, .light = kReferenceLight}, cpu_table);
            if (core::at(dir, 1) < 0.0) {
                const double across = std::hypot(core::at(dir, 0), core::at(dir, 2));
                const double flat = std::cos(vk::kHazeElevation) / std::max(across, kParallel);
                const rt::Dir level{core::at(dir, 0) * flat, std::sin(vk::kHazeElevation), core::at(dir, 2) * flat};
                const rt::Rgb haze =
                    rt::sky_radiance_ms(level, sun, {.view = rt::kSkyViewSteps, .light = kReferenceLight}, cpu_table);
                const double below = std::clamp(-std::asin(core::at(dir, 1)) / vk::kBelowFade, 0.0, 1.0);
                const double share = vk::kBelowShare * below * below * (3.0 - (2.0 * below));
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    core::at(want, channel) =
                        core::at(haze, channel) + ((core::at(want, channel) - core::at(haze, channel)) * share);
                }
            }
            const double e = std::asin(std::clamp(core::at(dir, 1), -1.0, 1.0));
            const double up = std::sqrt(std::clamp(e / (kPi / 2.0), 0.0, 1.0));
            const double night_share = vk::kNightHorizon + ((1.0 - vk::kNightHorizon) * up);
            const std::array<float, 4>& got = core::at(view.texels, (static_cast<std::size_t>(row) * view.width) + column);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const double exposed = (core::at(want, channel) * rt::sky_exposure() * core::at(scale, channel)) +
                                       (static_cast<double>(core::at(night, channel)) * night_share);
                errors.push_back(error_of(core::at(got, channel), exposed, kViewFloor));
            }
        }
    }
    return errors;
}

bool view_for(const vk::AtmosphereInput& input, vk::AtmosphereTexels* out)
{
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        vk::update_atmosphere(state, vk::outside_pass(state), input);
    }
    return read_table(vk::AtmosphereTable::kSkyView, out);
}

Vec3 doubles(const std::array<float, 3>& v)
{
    return {static_cast<double>(std::get<0>(v)), static_cast<double>(std::get<1>(v)), static_cast<double>(std::get<2>(v))};
}

void run_time_of_day(render::Gpu& gpu, Tally* tally)
{
    text::print("the time of day (tod):\n");
    Targets targets;
    tally->check(make_targets(gpu, kTargetWidth, kTargetHeight, false, &targets), "the targets made");
    rt::set_sky_capture({});
    rt::set_day_light({});
    vk::set_rt_sky_settings(sky_settings(false, false));
    // tod=level: no night term - the table and the picture as without the clock, to the bit, before and after one ran
    draw_frame(gpu, targets, sky_pose());
    std::vector<Rgb> plain_picture;
    vk::AtmosphereTexels plain_table;
    tally->check(read_colour(targets, &plain_picture) && read_table(vk::AtmosphereTable::kSkyView, &plain_table),
                 "tod=level: a pass read back");
    const std::array<float, 3> plain_sun = floats(to_sun());
    const rt::NativeDay day = rt::fit_native_day({.sun = rt::DayVec{0.3214F, 0.7660F, 0.5567F},
                                                  .have_sun = true,
                                                  .from_bake = true,
                                                  .state = rt::TodState::kAfternoon});
    vk::AtmosphereInput night_input;
    night_input.sun = plain_sun;
    night_input.night = rt::day_light_at(day, rt::kNightHours).night_sky; // (round S: the physical night)
    vk::AtmosphereTexels with_night;
    tally->check(view_for(night_input, &with_night), "the table with the night's light read back");
    vk::AtmosphereInput level_input;
    level_input.sun = plain_sun;
    vk::AtmosphereTexels again;
    tally->check(view_for(level_input, &again) && again.texels == plain_table.texels &&
                     with_night.texels != plain_table.texels,
                 "without the night's light the table is the level's to the bit (with it, not)");
    // the sky at the clock's times on a level's day (its baked sun heading 30, 50 degrees up) against the processor
    text::print("  (the processor's Psi table: a moment)\n");
    const rt::MultipleTable cpu_table = rt::multiple_table({.steps = rt::kMultipleSteps, .light = 64});
    struct Time {
        rt::TodChoice choice;
        const char* name;
    };
    const std::array<Time, 5> kTimes{{{{.preset = rt::TodPreset::kNoon}, "noon"},
                                      {{.preset = rt::TodPreset::kDusk}, "dusk"},
                                      {{.preset = rt::TodPreset::kClock, .hours = 19.2F}, "19:12 (twilight)"},
                                      {{.preset = rt::TodPreset::kClock, .hours = 21.5F}, "21:30"},
                                      {{.preset = rt::TodPreset::kNight}, "midnight"}}};
    std::array<double, kTimes.size()> zenith{};
    for (std::size_t i = 0; i < kTimes.size(); ++i) {
        const rt::DayLight light = rt::day_light_at(day, rt::preset_hours(core::at(kTimes, i).choice, day));
        vk::AtmosphereInput input;
        input.sun = light.sun;
        input.night = light.night_sky;
        vk::AtmosphereTexels view;
        const bool read = view_for(input, &view);
        const double elevation = std::asin(std::clamp(static_cast<double>(core::at(light.sun, 1)), -1.0, 1.0));
        const std::vector<double> errors = view_errors(view, elevation, light.night_sky, cpu_table);
        tally->check(read && mean_of(errors) < kMostViewErrorMean && percentile(errors, kNinetyNinth) < kMostViewError99,
                     text::format("  %s (the sun %.1f degrees up): the sky-view table against the processor's (%zu "
                                  "values): mean %.4f, 99th percentile %.4f",
                                  core::at(kTimes, i).name, elevation / kDegrees, errors.size(), mean_of(errors),
                                  percentile(errors, kNinetyNinth)));
        core::at(zenith, i) = luma(sky_view_at(view, {0.0, 1.0, 0.0}, doubles(light.sun)));
        tally->check(count_not_finite(view.texels) == 0, "  no NaN");
    }
    tally->check(
        core::at(zenith, 0) > core::at(zenith, 1) && core::at(zenith, 1) > core::at(zenith, 2) &&
            core::at(zenith, 2) > core::at(zenith, 3),
        text::format("  the zenith darkens from noon into the night (%.4f, %.4f, %.4f, %.4f; the sun's table at "
                     "midnight %.5f)",
                     core::at(zenith, 0), core::at(zenith, 1), core::at(zenith, 2), core::at(zenith, 3),
                     core::at(zenith, 4)));
    // (round S: the night's light physical - round NIGHTSKY: the night sky's own; the moon's is its own table) - exposed
    // as a night's frame is (its light about 1: the 16-bit table holds no 2e-8)
    {
        const rt::DayLight midnight = rt::day_light_at(day, rt::kNightHours);
        const double night_zenith = luma(doubles(midnight.night_sky));
        const double exposure = 1.0 / night_zenith;
        vk::AtmosphereInput input;
        input.sun = midnight.sun;
        input.exposure = static_cast<float>(exposure);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            core::at(input.night, channel) = static_cast<float>(core::at(midnight.night_sky, channel) * exposure);
        }
        vk::AtmosphereTexels view;
        const bool read = view_for(input, &view);
        const double got = read ? luma(sky_view_at(view, {0.0, 1.0, 0.0}, doubles(midnight.sun))) / exposure : 0.0;
        constexpr double kNightTolerance = 0.1;
        tally->check(std::abs(got - night_zenith) < night_zenith * kNightTolerance,
                     text::format("  at midnight the zenith is the night's own light (%.3e against %.3e; %.2e cd/m^2)",
                                  got, night_zenith, got * rt::unit_illuminance() / kPi));
    }
    // (round NIGHTSKY) the moon's own sky: the same model about the moon, x its light at the top - its table against the
    // processor's, and the moonlit sky away from the moon as measured (Krisciunas & Schaefer 1991: a full moon's sky
    // 60 - 120 degrees from it about 18.5 - 19.5 V mag / arcsec^2 at a dark site, 1.7 - 4.3 mcd/m^2; the old uniform
    // glow was 11 - 17)
    {
        const rt::DayLight midnight = rt::day_light_at(day, rt::kNightHours);
        const double moon_luma = luma(doubles(midnight.moon_top));
        vk::AtmosphereInput input;
        input.sun = midnight.sun;
        input.moon = midnight.moon;
        input.moon_light = midnight.moon_top;
        input.exposure = static_cast<float>(1.0 / moon_luma); // (the moon's table about where the day's sun's is)
        for (std::size_t channel = 0; channel < 3; ++channel) {
            core::at(input.night, channel) =
                static_cast<float>(static_cast<double>(core::at(midnight.night_sky, channel)) / moon_luma);
        }
        vk::AtmosphereTexels image;
        bool read = false;
        {
            vk::Backend& state = vk::backend();
            const std::scoped_lock lock(state.mutex);
            vk::update_atmosphere(state, vk::outside_pass(state), input);
        }
        read = read_image(vk::AtmosphereTable::kSkyView, &image);
        const vk::AtmosphereTexels moon_table = vk::sky_view_table_part(image, 1);
        const std::size_t marker = static_cast<std::size_t>(vk::kSkyViewMarkerRow) * rt::kSkyViewWidth;
        const bool marked = read && image.texels.size() > marker && core::at(core::at(image.texels, marker), 3) > 0.5F;
        const double moon_elevation = std::asin(std::clamp(static_cast<double>(core::at(midnight.moon, 1)), -1.0, 1.0));
        Rgb scale{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            core::at(scale, channel) = static_cast<double>(core::at(midnight.moon_top, channel)) / moon_luma;
        }
        const std::vector<double> errors = moon_table.texels.empty()
                                               ? std::vector<double>{1.0}
                                               : view_errors(moon_table, moon_elevation, {}, cpu_table, scale);
        tally->check(
            marked && mean_of(errors) < kMostViewErrorMean && percentile(errors, kNinetyNinth) < kMostViewError99,
            text::format("  midnight, the moon %.1f degrees up: its sky's table against the processor's about it "
                         "(%zu values): mean %.4f, 99th percentile %.4f",
                         moon_elevation / kDegrees, errors.size(), mean_of(errors), percentile(errors, kNinetyNinth)));
        // the sky 45 degrees up at right angles to the moon's azimuth, in cd/m^2 (the sun's table holds the night's own
        // light)
        const Vec3 to_moon = doubles(midnight.moon);
        const double flat = std::hypot(x_of(to_moon), z_of(to_moon));
        const Vec3 sky_dir = normalised({-z_of(to_moon) / flat, 1.0, x_of(to_moon) / flat});
        const vk::AtmosphereTexels sun_table = vk::sky_view_table_part(image, 0);
        const double unit = rt::unit_illuminance() / kPi / static_cast<double>(input.exposure);
        const double moonlit = luma(sky_view_at(moon_table, sky_dir, to_moon)) * unit;
        const double own = luma(sky_view_at(sun_table, sky_dir, doubles(midnight.sun))) * unit;
        // (Krisciunas & Schaefer's model there, V, extinction 0.17 - 0.3 mag / airmass: 4.9e-3 - 5.8e-3 cd/m^2)
        constexpr double kLeastMoonlit = 2.0e-3;
        constexpr double kMostMoonlit = 1.0e-2;
        const double apart = std::acos(std::clamp(dot(sky_dir, to_moon), -1.0, 1.0)) / kDegrees;
        tally->check(
            moonlit + own > kLeastMoonlit && moonlit + own < kMostMoonlit,
            text::format("  the full moon's sky %.0f degrees from it, 45 up: %.2e cd/m^2 (%.2e of it the moon's, "
                         "%.2e the night's own) - Krisciunas & Schaefer 4.9e-3 - 5.8e-3",
                         apart, moonlit + own, moonlit, own));
        // the moon's sky blue as the day's (Rayleigh's): blue over red there
        const Rgb colour = sky_view_at(moon_table, sky_dir, to_moon);
        tally->check(core::at(colour, 2) > core::at(colour, 0),
                     text::format("  the moonlit sky blue (%.3g %.3g %.3g)", core::at(colour, 0), core::at(colour, 1),
                                  core::at(colour, 2)));
    }
    // the composite at night: the moon's disc where it is, stars over the sky, none with the stars off
    const View view = view_from(sky_pose(), kTargetWidth, kTargetHeight);
    const Point middle{.x = kTargetWidth / 2.0, .y = kTargetHeight / 4.0};
    rt::DayLight night = rt::day_light_at(day, rt::kNightHours);
    // (the stars are physical - mostly fainter than this small frame shows them: a long exposure, 1000 x, for the
    // check; the sky table and the stars scale with it. Round PX: the state published physical, the frame's
    // pre-exposure with it - the clock's for the night x 1000)
    rt::set_camera_exposure(0.0F); // (no camera read: the night's own rule, 1 / its light - not this check's earlier frames')
    constexpr float kLongExposure = 1000.0F;
    night.pre_exposure = rt::pre_exposure_for(night) * kLongExposure;
    for (float& channel : night.night_sky) {
        channel /=
            kLongExposure; // (the night sky's own light added to the drawn sky as before: by the night's rule alone)
    }
    for (float& channel : night.moon_top) {
        channel /= kLongExposure; // (round NIGHTSKY: and the moon's own sky the same)
    }
    night.moon = floats(direction_at(view, middle));
    night.moon_disc = 1.0F;
    night.stars = 1.0F;
    rt::set_day_light(night);
    tally->check(draw_frame(gpu, targets, sky_pose()) == 1, "  a night pass ran");
    std::vector<Rgb> lit;
    vk::AtmosphereTexels night_table;
    vk::AtmosphereTexels night_image;
    const bool read_night = read_colour(targets, &lit) && read_image(vk::AtmosphereTable::kSkyView, &night_image);
    night_table = vk::sky_view_table_part(night_image, 0);
    const vk::AtmosphereTexels night_moon_table = vk::sky_view_table_part(night_image, 1); // (round NIGHTSKY)
    const Vec3 night_moon = doubles(night.moon);
    const Rgb moon =
        read_night ? core::at(lit, (static_cast<std::size_t>(middle.y) * kTargetWidth) + static_cast<std::size_t>(middle.x))
                   : Rgb{};
    constexpr double kMoonShown = 0.9;
    tally->check(read_night && luma(moon) > kMoonShown,
                 text::format("  the moon's disc drawn where it is (%.3f %.3f %.3f)", core::at(moon, 0),
                              core::at(moon, 1), core::at(moon, 2)));
    // stars: sky pixels away from the moon brighter than the table's sky by a step
    const Vec3 night_sun = doubles(night.sun);
    const auto count_stars = [&view, &night_table, &night_moon_table, &night_sun, &night_moon,
                              &middle](const std::vector<Rgb>& picture) {
        constexpr double kStep = 0.08;
        constexpr double kAwayFromMoon = 40.0; // pixels
        int count = 0;
        for (int row = 2; row < static_cast<int>(kTargetHeight) - 2; ++row) {
            for (int column = 2; column < static_cast<int>(kTargetWidth) - 2; ++column) {
                bool sky = false;
                if (!clear_cut(view, column, row, &sky) || !sky ||
                    std::hypot(column - middle.x, row - middle.y) < kAwayFromMoon) {
                    continue;
                }
                const Vec3 toward =
                    direction_at(view, {.x = static_cast<double>(column), .y = static_cast<double>(row)});
                Rgb linear = sky_view_at(night_table, toward, night_sun);
                if (!night_moon_table.texels.empty()) {
                    const Rgb moonlit = sky_view_at(night_moon_table, toward, night_moon); // (round NIGHTSKY)
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        core::at(linear, channel) += core::at(moonlit, channel);
                    }
                }
                const Rgb& got = core::at(picture, (static_cast<std::size_t>(row) * kTargetWidth) + column);
                const double want = std::pow(luma(linear), 1.0 / rt::kDisplayGamma);
                count += luma(got) > want + kStep ? 1 : 0;
            }
        }
        return count;
    };
    const int stars = read_night ? count_stars(lit) : 0;
    night.stars = 0.0F;
    night.moon_disc = 0.0F;
    rt::set_day_light(night);
    draw_frame(gpu, targets, sky_pose());
    std::vector<Rgb> dark;
    const int no_stars = read_colour(targets, &dark) ? count_stars(dark) : -1;
    tally->check(stars > 0 && no_stars == 0,
                 text::format("  stars over the night sky (%d pixels a step over it), none with them off (%d)", stars,
                              no_stars));
    // and back to tod=level: the picture as before the clock ran
    rt::set_day_light({});
    draw_frame(gpu, targets, sky_pose());
    std::vector<Rgb> back;
    tally->check(read_colour(targets, &back) && back == plain_picture,
                 "tod=level again: every pixel as before the clock ran");
    vk::set_rt_sky_settings({});
    release_targets(gpu, targets);
}

// --- 2. the level's sky ----------------------------------------------------------------------------------------------------

constexpr uint32_t kFace = 64;
// A painted sky: blue darkening upward, white cloud blobs 10 - 40 degrees up, a dark sea below the horizon (with
// `khaki_ring`: a khaki ring from 6 degrees down to the horizon, as some domes paint the far ground).
std::vector<uint8_t> painted_sky()
{
    constexpr uint32_t kFaces = 6;
    constexpr uint32_t kAcross = 3;
    constexpr Rgb kSea{0.10, 0.20, 0.30};
    constexpr Rgb kLow{0.75, 0.82, 0.95};  // the sky at the horizon
    constexpr Rgb kRise{0.45, 0.32, 0.05}; // darker by this overhead
    constexpr Rgb kCloud{0.93, 0.93, 0.95};
    constexpr double kCloudLowest = 10.0; // degrees
    constexpr double kCloudHighest = 40.0;
    constexpr double kCloudLobes = 5.0; // round the horizon
    constexpr double kCloudEdge = 0.4;
    std::vector<uint8_t> bytes(static_cast<std::size_t>(kFace) * kAcross * kFace * 2 * kPixelBytes);
    for (uint32_t face = 0; face < kFaces; ++face) {
        for (uint32_t row = 0; row < kFace; ++row) {
            for (uint32_t column = 0; column < kFace; ++column) {
                const rt::CaptureTexel texel = rt::capture_texel({.face = face, .x = column, .y = row}, kFace);
                const double elevation = std::asin(core::at(texel.direction, 1)) / kDegrees;
                const double azimuth = std::atan2(core::at(texel.direction, 2), core::at(texel.direction, 0));
                Rgb rgb = kSea;
                if (elevation >= -1.0) {
                    const double height = std::clamp(elevation / 90.0, 0.0, 1.0);
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        core::at(rgb, channel) = core::at(kLow, channel) - (core::at(kRise, channel) * height);
                    }
                    if (elevation > kCloudLowest && elevation < kCloudHighest &&
                        std::sin(azimuth * kCloudLobes) > kCloudEdge) {
                        rgb = kCloud;
                    }
                }
                const std::size_t at = ((static_cast<std::size_t>(((face / kAcross) * kFace) + row) * kFace * kAcross) +
                                        (static_cast<std::size_t>(face % kAcross) * kFace) + column) *
                                       kPixelBytes;
                core::at(bytes, at + 0) = static_cast<uint8_t>(std::lround(core::at(rgb, 2) * kByteMax));
                core::at(bytes, at + 1) = static_cast<uint8_t>(std::lround(core::at(rgb, 1) * kByteMax));
                core::at(bytes, at + 2) = static_cast<uint8_t>(std::lround(core::at(rgb, 0) * kByteMax));
                core::at(bytes, at + 3) = kOpaqueByte;
            }
        }
    }
    return bytes;
}

// A capture texture holding `bytes` (3 x 2 faces of kFace; nullptr: it couldn't be made).
render::GpuTexture* capture_texture(render::Gpu& gpu, const std::vector<uint8_t>& bytes)
{
    render::GpuTexture* texture = nullptr;
    const bool made = gpu.create_texture({.width = kFace * 3,
                                          .height = kFace * 2,
                                          .levels = 1,
                                          .usage = 0,
                                          .format = value::kFormatA8R8G8B8,
                                          .pool = value::kPoolManaged},
                                         &texture) == value::kResultOk;
    render::GpuLockedRect locked{};
    bool filled = made && gpu.lock_texture(texture, 0, &locked, nullptr, 0) == value::kResultOk;
    if (filled) {
        const std::size_t row_bytes = static_cast<std::size_t>(kFace) * 3 * kPixelBytes;
        const std::span<uint8_t> into(static_cast<uint8_t*>(locked.bits),
                                      static_cast<std::size_t>(locked.pitch) * (static_cast<std::size_t>(kFace) * 2));
        for (uint32_t row = 0; row < kFace * 2; ++row) {
            std::memcpy(&core::at(into, static_cast<std::size_t>(row) * static_cast<std::size_t>(locked.pitch)),
                        &core::at(bytes, static_cast<std::size_t>(row) * row_bytes), row_bytes);
        }
        filled = gpu.unlock_texture(texture, 0) == value::kResultOk;
    }
    if (!filled && texture != nullptr) {
        gpu.release_texture(texture);
        texture = nullptr;
    }
    return texture;
}

// Below the horizon the horizon's haze, not the capture's dark sea: just under it the table's colour is the one just
// above it (no band), lower down it stays within the haze and the model's ground (never the sea's blue-black).
void check_below_horizon(const vk::AtmosphereTexels& view, Tally* tally)
{
    constexpr int kAzimuths = 32;
    constexpr double kAbove = 0.8; // degrees
    constexpr double kBelow = -0.8;
    constexpr double kDeep = -8.0;
    constexpr double kMostStep = 0.08;  // the luma's change across the horizon (relative)
    constexpr double kMostTint = 0.04;  // the chromaticity's
    constexpr double kLeastDeep = 0.35; // 8 degrees down: at least this share of the horizon's luma
    double worst_step = 0.0;
    double worst_tint = 0.0;
    double darkest = 1.0;
    const auto toward = [](double elevation, double azimuth) {
        const double up = elevation * kDegrees;
        return Vec3{std::cos(up) * std::cos(azimuth), std::sin(up), std::cos(up) * std::sin(azimuth)};
    };
    for (int index = 0; index < kAzimuths; ++index) {
        const double azimuth = 2.0 * kPi * (index + kHalf) / kAzimuths;
        const Rgb above = sky_view_at(view, toward(kAbove, azimuth), to_sun());
        const Rgb below = sky_view_at(view, toward(kBelow, azimuth), to_sun());
        const Rgb deep = sky_view_at(view, toward(kDeep, azimuth), to_sun());
        const double la = std::max(luma(above), kTinyLuma);
        worst_step = std::max(worst_step, std::abs(luma(below) - la) / la);
        const double sa = core::at(above, 0) + core::at(above, 1) + core::at(above, 2);
        const double sb = core::at(below, 0) + core::at(below, 1) + core::at(below, 2);
        for (std::size_t ch = 0; ch < 3; ++ch) {
            worst_tint = std::max(worst_tint, std::abs((core::at(below, ch) / std::max(sb, kTinyLuma)) -
                                                       (core::at(above, ch) / std::max(sa, kTinyLuma))));
        }
        darkest = std::min(darkest, luma(deep) / la);
    }
    tally->check(worst_step < kMostStep && worst_tint < kMostTint && darkest > kLeastDeep,
                 text::format("  below the horizon the horizon's haze, not the capture's sea: across it luma %.3f, "
                              "tint %.4f; 8 degrees down at least %.2f of the horizon's luma",
                              worst_step, worst_tint, darkest));
}

void run_level(render::Gpu& gpu, Tally* tally)
{
    text::print("the level's sky (nothing of its painted dome used - round S2: the clouds' cover the weather's):\n");
    const std::vector<uint8_t> bytes = painted_sky();
    Targets targets;
    make_targets(gpu, kTargetWidth, kTargetHeight, false, &targets);
    // the table without any capture: the model's
    rt::set_sky_capture({});
    vk::RtSkySettings settings = sky_settings(true, false);
    vk::set_rt_sky_settings(settings);
    draw_frame(gpu, targets, sky_pose());
    vk::AtmosphereTexels bare;
    tally->check(read_table(vk::AtmosphereTable::kSkyView, &bare), "a pass without a capture: the table read back");
    render::GpuTexture* texture = capture_texture(gpu, bytes);
    tally->check(texture != nullptr, "a capture texture painted (a blue sky, white clouds, a dark sea)");
    rt::set_sky_capture({.texture = texture, .face_size = kFace, .serial = kPaintedSerial, .scene = 1, .clear = {}});
    settings.coverage = vk::kRtCloudCoverageAuto;
    vk::set_rt_sky_settings(settings);
    rt::set_cloud_cover(rt::CloudCoverSource::kSettings, -1.0F); // (auto - as renderer_choice.cpp puts it)
    tally->check(draw_frame(gpu, targets, sky_pose()) == 1, "a pass with the capture (coverage auto)");
    const vk::RtSkyLevel level = vk::rt_sky_level();
    tally->check(level.capture_serial == kPaintedSerial &&
                     std::abs(level.coverage - rt::weather_cloud_cover(rt::Weather::kClear)) < 1e-6F,
                 text::format("  auto: the weather's cover (clear air: %.3f - 1 okta), not the painted dome's clouds",
                              static_cast<double>(level.coverage)));
    vk::AtmosphereTexels view;
    tally->check(read_table(vk::AtmosphereTable::kSkyView, &view) && view.texels == bare.texels,
                 "  the sky-view table the model's to the bit: the painted sky's colours never tint it");
    check_below_horizon(view, tally);
    // the cover follows the weather: misty air's low deck, rain's overcast, an explicit number over both
    rt::set_weather(rt::Weather::kMisty);
    draw_frame(gpu, targets, sky_pose());
    const float misty = vk::rt_sky_level().coverage;
    rt::set_cloud_cover(rt::CloudCoverSource::kRain, 1.0F);
    draw_frame(gpu, targets, sky_pose());
    const float raining = vk::rt_sky_level().coverage;
    rt::set_cloud_cover(rt::CloudCoverSource::kRain, -1.0F);
    rt::set_cloud_cover(rt::CloudCoverSource::kSettings, 0.3F);
    draw_frame(gpu, targets, sky_pose());
    const float given = vk::rt_sky_level().coverage;
    rt::set_cloud_cover(rt::CloudCoverSource::kSettings, -1.0F);
    rt::set_weather(rt::Weather::kClear);
    tally->check(std::abs(misty - rt::kMistyAirCover) < 1e-6F && raining == 1.0F && std::abs(given - 0.3F) < 1e-6F,
                 text::format("  auto follows the weather: misty %.3f (6 oktas), raining %.2f (overcast), "
                              "rt_cloud_coverage=0.3 given %.2f",
                              static_cast<double>(misty), static_cast<double>(raining), static_cast<double>(given)));
    rt::set_sky_capture({});
    vk::set_rt_sky_settings({});
    release_targets(gpu, targets);
    gpu.release_texture(texture);
}

// --- 3. the composite --------------------------------------------------------------------------------------------------

void run_composite(render::Gpu& gpu, bool floats, Tally* tally)
{
    text::print("the composite (%s target):\n", floats ? "16-bit float, rt_hdr=1" : "8-bit, rt_hdr=0");
    vk::set_rt_sky_settings(sky_settings(false, floats)); // (before the targets: their depth made samplable)
    Targets targets;
    tally->check(make_targets(gpu, kTargetWidth, kTargetHeight, floats, &targets), "the targets made");
    rt::set_sky_capture({});
    vk::set_rt_sky_settings({});
    draw_frame(gpu, targets, sky_pose());
    std::vector<Rgb> before;
    read_colour(targets, &before);
    vk::set_rt_sky_settings(sky_settings(false, floats));
    tally->check(draw_frame(gpu, targets, sky_pose()) == 1, "the pass ran");
    std::vector<Rgb> after;
    vk::AtmosphereTexels table;
    tally->check(read_colour(targets, &after) && read_table(vk::AtmosphereTable::kSkyView, &table), "read back");
    const View view = view_from(sky_pose(), kTargetWidth, kTargetHeight);
    std::vector<double> sky_errors;
    int surfaces = 0;
    int surfaces_changed = 0;
    double brightest = 0.0;
    for (int row = 2; row < static_cast<int>(kTargetHeight) - 2; ++row) {
        for (int column = 2; column < static_cast<int>(kTargetWidth) - 2; ++column) {
            bool sky = false;
            if (!clear_cut(view, column, row, &sky)) {
                continue;
            }
            const std::size_t pixel = (static_cast<std::size_t>(row) * kTargetWidth) + column;
            if (!sky) {
                ++surfaces;
                surfaces_changed += core::at(before, pixel) != core::at(after, pixel) ? 1 : 0;
                continue;
            }
            const Rgb linear = sky_view_at(
                table, direction_at(view, {.x = static_cast<double>(column), .y = static_cast<double>(row)}), to_sun());
            for (std::size_t channel = 0; channel < 3; ++channel) {
                double want = core::at(linear, channel); // (round F: the sky written as linear light)
                if (!floats) {
                    want = std::min(want, 1.0);
                }
                brightest = std::max(brightest, core::at(core::at(after, pixel), channel));
                sky_errors.push_back(floats ? error_of(core::at(core::at(after, pixel), channel), want, kFloatFloor)
                                            : std::abs(core::at(core::at(after, pixel), channel) - want));
            }
        }
    }
    tally->check(
        !sky_errors.empty() && percentile(sky_errors, kNinetyNinth) < (floats ? kMostFloatError99 : kMostByteError99),
        text::format("every clear-cut sky pixel the sky-view table's colour (%zu values; 99th percentile %.4f)",
                     sky_errors.size(), percentile(sky_errors, kNinetyNinth)));
    tally->check(surfaces > kLeastSurfaces && surfaces_changed == 0,
                 text::format("every surface pixel unchanged (%d of %d changed)", surfaces_changed, surfaces));
    tally->check(floats || brightest <= 1.0,
                 text::format("the brightest sky value %.3f (8-bit: at most 1)", brightest));
    vk::set_rt_sky_settings({});
    release_targets(gpu, targets);
}

// --- 4. the clouds -----------------------------------------------------------------------------------------------------

bool read_sky(vk::RtSkyImage which, vk::RtSkyTexels* out)
{
    vk::Backend& state = vk::backend();
    const std::scoped_lock lock(state.mutex);
    return vk::read_rt_sky_image(state, {0, 0, kTargetWidth, kTargetHeight}, which, out);
}

// A low-resolution texel.
struct Texel {
    uint32_t x = 0;
    uint32_t y = 0;
};

// interleaved gradient noise + the frame's offset, as the shader (vulkan_rt_sky_pass.cpp jitter_at), in floats
float jitter_of(const Texel& texel, float offset)
{
    constexpr float kAcross = 0.06711056F;
    constexpr float kDown = 0.00583715F;
    constexpr float kScale = 52.9829189F;
    const float inner = (kAcross * static_cast<float>(texel.x)) + (kDown * static_cast<float>(texel.y));
    const float first = inner - std::floor(inner);
    const float scaled = kScale * first;
    const float noise = scaled - std::floor(scaled);
    const float shifted = noise + offset;
    return shifted - std::floor(shifted);
}

// the direction the device marches for a low-resolution texel (vulkan_rt_sky_pass.cpp low_centre / direction_of)
Vec3 march_direction(const vk::RtSkyFrame& frame, const Texel& texel)
{
    const double px = (static_cast<double>(texel.x) * frame.scale) + (kHalf * (frame.scale - 1.0));
    const double py = (static_cast<double>(texel.y) * frame.scale) + (kHalf * (frame.scale - 1.0));
    const std::array<float, vk::kSkyMatrixFloats>& matrix = frame.to_world; // column-major
    constexpr std::size_t kSide = 4;
    std::array<double, kSide> w{};
    for (std::size_t row = 0; row < kSide; ++row) {
        core::at(w, row) = (core::at(matrix, row) * px) + (core::at(matrix, kSide + row) * py) +
                           (core::at(matrix, (2 * kSide) + row) * kHalf) + core::at(matrix, (3 * kSide) + row);
    }
    return normalised({(core::at(w, 0) / core::at(w, 3)) - core::at(frame.camera, 0),
                       (core::at(w, 1) / core::at(w, 3)) - core::at(frame.camera, 1),
                       (core::at(w, 2) / core::at(w, 3)) - core::at(frame.camera, 2)});
}

// The device's noise against rt_clouds.h's texels (sampled through the three textures).
void check_noise(const rt::CloudNoise& noise, Tally* tally)
{
    constexpr uint32_t kStepX = 37;
    constexpr uint32_t kStepY = 59;
    constexpr uint32_t kStepZ = 83;
    int noise_checked = 0;
    int noise_off = 0;
    const auto off_by = [](const std::vector<uint8_t>& bytes, std::size_t at, double want) {
        return std::abs(core::at(bytes, at) - std::lround(want * kByteMax)) > 1 ? 1 : 0;
    };
    for (uint32_t index = 0; index < kNoiseSamples; ++index) {
        const uint32_t x = (index * kStepX) % rt::kCloudShapeSize;
        const uint32_t y = (index * kStepY) % rt::kCloudShapeSize;
        const uint32_t z = (index * kStepZ) % rt::kCloudShapeSize;
        const uint32_t dx = x % rt::kCloudDetailSize;
        const uint32_t dy = y % rt::kCloudDetailSize;
        const uint32_t dz = z % rt::kCloudDetailSize;
        const std::array<double, 4> shape = rt::cloud_shape_texel(x, y, z);
        const std::array<double, 4> detail = rt::cloud_detail_texel(dx, dy, dz);
        const std::array<double, 4> weather = rt::cloud_weather_texel({x * 2, y * 2});
        const std::size_t at = (((static_cast<std::size_t>(z) * rt::kCloudShapeSize) + y) * rt::kCloudShapeSize) + x;
        const std::size_t at_detail =
            (((static_cast<std::size_t>(dz) * rt::kCloudDetailSize) + dy) * rt::kCloudDetailSize) + dx;
        const std::size_t at_weather =
            (static_cast<std::size_t>(y * 2) * rt::kCloudWeatherSize) + (static_cast<std::size_t>(x) * 2);
        for (std::size_t channel = 0; channel < kPixelBytes; ++channel) {
            noise_off += off_by(noise.shape, (at * kPixelBytes) + channel, core::at(shape, channel));
            noise_off += off_by(noise.detail, (at_detail * kPixelBytes) + channel, core::at(detail, channel));
            noise_off += off_by(noise.weather, (at_weather * kPixelBytes) + channel, core::at(weather, channel));
            noise_checked += 3;
        }
    }
    tally->check(noise_off <= noise_checked / kNoiseSlack,
                 text::format("the device's noise is rt_clouds.h's (%d of %d values more than a step off)", noise_off,
                              noise_checked));
}

// Every marched texel against the processor's march of the same ray on the device's noise.
void check_march(const rt::CloudNoise& noise, const vk::RtSkyTexels& march, const vk::RtSkyTexels& info, Tally* tally)
{
    const vk::RtSkyFrame frame = vk::rt_sky_frame();
    // (the sky's light on the clouds: the drawn sky's table, as the march reads it - rt_clouds.h cloud_sky_light)
    vk::AtmosphereTexels table;
    const bool table_read = read_image(vk::AtmosphereTable::kSkyView, &table); // (both tables, as the march reads them)
    tally->check(table_read, "the sky-view table read back (the clouds' sky light)");
    const rt::CloudSkyLight sky = rt::cloud_sky_light(table.texels);
    std::vector<double> t_errors;
    std::vector<double> l_errors;
    int marched = 0;
    int clouded = 0;
    for (uint32_t row = 0; row < march.height; ++row) {
        for (uint32_t column = 0; column < march.width; ++column) {
            const std::size_t index = (static_cast<std::size_t>(row) * march.width) + column;
            if (core::at(core::at(info.texels, index), 1) < kHalfF) {
                continue;
            }
            ++marched;
            rt::CloudRay ray;
            ray.camera_altitude = frame.camera_altitude;
            ray.offset = frame.offset;
            ray.direction = march_direction(frame, {.x = column, .y = row});
            ray.to_sun = {core::at(frame.sun, 0), core::at(frame.sun, 1), core::at(frame.sun, 2)};
            ray.coverage = frame.coverage;
            ray.density_scale = 1.0;
            ray.steps = frame.steps;
            ray.jitter = jitter_of({.x = column, .y = row}, frame.jitter_offset);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                core::at(ray.sun_light, channel) = core::at(frame.sun_light, channel);
                core::at(ray.ambient_bottom, channel) = core::at(sky.bottom, channel) + core::at(frame.sky_glow, channel);
                core::at(ray.ambient_top, channel) = core::at(sky.top, channel) + core::at(frame.sky_glow, channel);
            }
            const rt::CloudResult want = rt::march_clouds(noise, ray);
            const std::array<float, 4>& got = core::at(march.texels, index);
            t_errors.push_back(std::abs(core::at(got, 3) - want.transmittance));
            const double light = luma({core::at(want.light, 0), core::at(want.light, 1), core::at(want.light, 2)});
            l_errors.push_back(std::abs(luma({core::at(got, 0), core::at(got, 1), core::at(got, 2)}) - light) /
                               std::max(kLightFloor, light));
            clouded += want.transmittance < kCloudy ? 1 : 0;
        }
    }
    tally->check(marched > kLeastMarched && clouded > marched / kCloudedShare,
                 text::format("%d texels marched (sky in their block), %d with cloud", marched, clouded));
    tally->check(percentile(t_errors, kNinetyFifth) < kMostTransmittance95 &&
                     mean_of(t_errors) < kMostTransmittanceMean,
                 text::format("  the transmittance against the processor's march: mean %.4f, 95th percentile %.4f",
                              mean_of(t_errors), percentile(t_errors, kNinetyFifth)));
    tally->check(percentile(l_errors, kNinetyFifth) < kMostLight95 && mean_of(l_errors) < kMostLightMean,
                 text::format("  the light against it (relative): mean %.4f, 95th percentile %.4f", mean_of(l_errors),
                              percentile(l_errors, kNinetyFifth)));
    tally->check(count_not_finite(march.texels) == 0, "  no NaN in the march");
}

// After still frames the history changes less from frame to frame than the march does.
void check_steady(render::Gpu& gpu, const Targets& targets, const vk::RtSkyTexels& info, Tally* tally)
{
    vk::RtSkyTexels last;
    vk::RtSkyTexels history;
    vk::RtSkyTexels previous_march;
    vk::RtSkyTexels now;
    constexpr int kStillFrames = 30;
    for (int index = 0; index < kStillFrames; ++index) {
        draw_frame(gpu, targets, sky_pose());
        if (index >= kStillFrames - 2) {
            last = history;
            read_sky(vk::RtSkyImage::kHistory, &history);
            previous_march = now;
            read_sky(vk::RtSkyImage::kMarch, &now);
        }
    }
    double history_change = 0.0;
    double march_change = 0.0;
    for (std::size_t texel = 0; texel < now.texels.size(); ++texel) {
        if (core::at(core::at(info.texels, texel), 1) > kHalfF) {
            history_change +=
                std::abs(core::at(core::at(history.texels, texel), 3) - core::at(core::at(last.texels, texel), 3));
            march_change += std::abs(core::at(core::at(now.texels, texel), 3) -
                                     core::at(core::at(previous_march.texels, texel), 3));
        }
    }
    tally->check(vk::rt_sky_frame().history && history_change < kSteadier * std::max(march_change, kTinyChange),
                 text::format("after %d still frames the history steadier than the march (changes %.3f against %.3f)",
                              kStillFrames, history_change, march_change));
    tally->check(count_not_finite(history.texels) == 0, "  no NaN in the history");
}

// The first frame of a new view seeded (vulkan_rt_sky_pass.h kSkySeedFrames): its history already near what 30 still
// frames converge to - nearer than one frame's march, the clouds don't shimmer into place.
void check_seeded(const vk::RtSkyTexels& first_march, const vk::RtSkyTexels& first_history, const vk::RtSkyTexels& info,
                  Tally* tally)
{
    vk::RtSkyTexels settled;
    read_sky(vk::RtSkyImage::kHistory, &settled);
    double seeded_off = 0.0;
    double march_off = 0.0;
    const std::size_t count = std::min({settled.texels.size(), first_history.texels.size(), first_march.texels.size()});
    for (std::size_t texel = 0; texel < count; ++texel) {
        if (core::at(core::at(info.texels, texel), 1) > kHalfF) {
            const float want = core::at(core::at(settled.texels, texel), 3);
            seeded_off += std::abs(core::at(core::at(first_history.texels, texel), 3) - want);
            march_off += std::abs(core::at(core::at(first_march.texels, texel), 3) - want);
        }
    }
    constexpr double kNearer = 0.6;
    tally->check(count > 0 && seeded_off < kNearer * std::max(march_off, kTinyChange),
                 text::format("the first frame seeded: its history off the settled one by %.3f, one march by %.3f",
                              seeded_off, march_off));
}

// A texel's 3 x 3 neighbourhood's least and most (its marched texels').
struct Bounds {
    std::array<float, 4> least{};
    std::array<float, 4> most{};
};
Bounds bounds_round(const vk::RtSkyTexels& march, const vk::RtSkyTexels& info, int column, int row)
{
    const auto width = static_cast<int>(march.width);
    const auto height = static_cast<int>(march.height);
    Bounds out{.least = core::at(march.texels, (static_cast<std::size_t>(row) * width) + column),
               .most = core::at(march.texels, (static_cast<std::size_t>(row) * width) + column)};
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const std::size_t neighbour = (static_cast<std::size_t>(std::clamp(row + dy, 0, height - 1)) * width) +
                                          std::clamp(column + dx, 0, width - 1);
            if (core::at(core::at(info.texels, neighbour), 1) <= kHalfF) {
                continue;
            }
            for (std::size_t channel = 0; channel < kPixelBytes; ++channel) {
                core::at(out.least, channel) =
                    std::min(core::at(out.least, channel), core::at(core::at(march.texels, neighbour), channel));
                core::at(out.most, channel) =
                    std::max(core::at(out.most, channel), core::at(core::at(march.texels, neighbour), channel));
            }
        }
    }
    return out;
}

// The share of the sky above 12 degrees that is clear (transmittance over 0.9) at a coverage (as the settings give it:
// rt::cloud_amount applied) - (round L) seen from a 5 x 5 grid of places over the weather map's whole period (three
// places 30 km apart sampled its patches too sparsely: a quarter's cover read 92 % clear while the map's columns are a
// quarter clouded), each direction its share of the solid angle (elevations even in their sine); the processor's march on
// the device's noise.
double clear_share(const rt::CloudNoise& noise, double coverage)
{
    constexpr int kAzimuths = 12;
    constexpr int kElevations = 6;
    constexpr double kLowest = 12.0; // degrees
    constexpr double kClearSky = 0.9;
    constexpr int kPlacesSide = 5;
    int clear = 0;
    int total = 0;
    const double lowest_sine = std::sin(kLowest * kDegrees);
    for (int px = 0; px < kPlacesSide; ++px) {
        for (int pz = 0; pz < kPlacesSide; ++pz) {
            const double place_x = (px + kHalf) / kPlacesSide * rt::kCloudWeatherScale;
            const double place_z = (pz + kHalf) / kPlacesSide * rt::kCloudWeatherScale;
            for (int rise = 0; rise < kElevations; ++rise) {
                const double sine = lowest_sine + ((1.0 - lowest_sine) * (rise + kHalf) / kElevations);
                const double elevation = std::asin(sine);
                for (int round = 0; round < kAzimuths; ++round) {
                    const double azimuth = 2.0 * kPi * (round + kHalf) / kAzimuths;
                    rt::CloudRay ray;
                    ray.camera_altitude = rt::kViewerAltitude;
                    ray.offset = {place_x, place_z};
                    ray.direction = {std::cos(elevation) * std::cos(azimuth), std::sin(elevation),
                                     std::cos(elevation) * std::sin(azimuth)};
                    ray.to_sun = to_sun();
                    ray.coverage = rt::cloud_amount(coverage);
                    ray.steps = rt::kCloudDefaultSteps;
                    clear += rt::march_clouds(noise, ray).transmittance > kClearSky ? 1 : 0;
                    ++total;
                }
            }
        }
    }
    return static_cast<double>(clear) / std::max(total, 1);
}

// The gaps: for each coverage the clear share within its bounds - a quarter: mostly clear, half way: about half,
// three quarters: still clear gaps between the clouds (no grey sheet), overcast only at 1; and the whole curve printed.
void check_gaps(const rt::CloudNoise& noise, Tally* tally)
{
    struct Bounds {
        double coverage;
        double least_clear;
        double most_clear;
    };
    constexpr std::array<Bounds, 4> kBounds{{
        {.coverage = 0.25, .least_clear = 0.6, .most_clear = 0.92},
        {.coverage = 0.5, .least_clear = 0.3, .most_clear = 0.7},
        {.coverage = 0.75, .least_clear = 0.08, .most_clear = 0.45},
        {.coverage = 1.0, .least_clear = 0.0, .most_clear = 0.1},
    }};
    for (const Bounds& bounds : kBounds) {
        const double share = clear_share(noise, bounds.coverage);
        tally->check(share >= bounds.least_clear && share <= bounds.most_clear,
                     text::format("coverage %.2f: %.0f%% of the sky above 12 degrees clear (%.0f - %.0f%% wanted)",
                                  bounds.coverage, 100.0 * share, 100.0 * bounds.least_clear,
                                  100.0 * bounds.most_clear));
    }
    constexpr int kSweep = 10;
    std::string curve;
    for (int step = 0; step <= kSweep; ++step) {
        const double coverage = static_cast<double>(step) / kSweep;
        curve += text::format(" %.1f:%.0f%%", coverage, 100.0 * clear_share(noise, coverage));
    }
    text::print("  (clear by coverage:%s)\n", curve.c_str());
}

// The layer is a shell round the planet: a level ray meets its base where the sphere says (about 134 km off, not never),
// and a ray meeting it 50 km away meets it d^2 / 2R lower than a flat layer would be - the far clouds sink toward the
// horizon, foreshortened, instead of a ceiling running out to it.
void check_curvature(Tally* tally)
{
    constexpr double kMostError = 1e-6; // relative
    constexpr double kMostDropError = 0.01;
    constexpr double kFar = 50000.0; // metres
    constexpr double kKilometre = 1000.0;
    const double camera = rt::kViewerAltitude;
    const rt::CloudSpan level = rt::cloud_layer_span(camera, {1.0, 0.0, 0.0});
    const double base = rt::kGroundRadius + rt::kCloudBase;
    const double from = rt::kGroundRadius + camera;
    const double want = std::sqrt((base * base) - (from * from));
    // the ray whose entry lies kFar away across: its height there over the camera's tangent plane
    const double drop = (kFar * kFar) / (2.0 * rt::kGroundRadius);
    const double rise = std::sqrt((base * base) - (kFar * kFar)) - from; // exact: the base's height at kFar across
    const double elevation = std::atan2(rise, kFar);
    const rt::CloudSpan distant = rt::cloud_layer_span(camera, {std::cos(elevation), std::sin(elevation), 0.0});
    const double across = distant.enter * std::cos(elevation);
    const double height = distant.enter * std::sin(elevation);
    const double flat = rt::kCloudBase - camera;
    tally->check(std::abs(level.enter - want) / want < kMostError && std::abs(across - kFar) / kFar < kMostError &&
                     std::abs((flat - height) - drop) / drop < kMostDropError,
                 text::format("the layer curves with the planet: a level ray meets its base %.1f km away; 50 km across "
                              "the base is %.0f m over the camera, %.0f m below a flat layer (d^2 / 2R: %.0f)",
                              level.enter / kKilometre, height, flat - height, drop));
}

// A turned camera: every history texel held inside this frame's neighbourhood (no ghost).
void check_turned(render::Gpu& gpu, const Targets& targets, Tally* tally)
{
    draw_frame(gpu, targets, turned_pose());
    vk::RtSkyTexels march;
    vk::RtSkyTexels info;
    vk::RtSkyTexels history;
    read_sky(vk::RtSkyImage::kMarch, &march);
    read_sky(vk::RtSkyImage::kMarchInfo, &info);
    read_sky(vk::RtSkyImage::kHistory, &history);
    int outside = 0;
    int checked = 0;
    for (int row = 0; std::cmp_less(row, march.height); ++row) {
        for (int column = 0; std::cmp_less(column, march.width); ++column) {
            const std::size_t index = (static_cast<std::size_t>(row) * march.width) + column;
            if (core::at(core::at(info.texels, index), 1) < kHalfF) {
                continue;
            }
            const Bounds bounds = bounds_round(march, info, column, row);
            ++checked;
            for (std::size_t channel = 0; channel < kPixelBytes; ++channel) {
                const float value = core::at(core::at(history.texels, index), channel);
                const float slack = kClampSlack + (kClampSlack * std::abs(core::at(bounds.most, channel)));
                outside +=
                    value < core::at(bounds.least, channel) - slack || value > core::at(bounds.most, channel) + slack
                        ? 1
                        : 0;
            }
        }
    }
    tally->check(
        checked > kLeastChecked && outside == 0,
        text::format("a camera turned 8 degrees: every history texel within this frame's 3 x 3 neighbourhood (%d "
                     "outside of %d texels) - no ghost",
                     outside, checked));
}

// (added by the volumetric light) The clouds' shadow map (vulkan_rt_sky_pass.h CloudShadowMap - the shadows on the
// ground and the light shafts in the air both read it): made at the viewport's opaque_drawn toward the scene's light;
// each texel the light's transmittance through the layer from where it lies on the cloud base - against the
// processor's (rt_clouds.h cloud_density, the same samples) - and the map holding gaps and shadows (at the check's
// coverage both a good share: the lit columns and the shade the shafts are made of).
constexpr double kMostMapError = 0.025; // (16-bit floats, the noise's filtering - the device's 8-bit sub-texel weights; round L's cover amounts put more edges under the sampled texels: 0.0217 met)
constexpr double kMapOpen = 0.8;         // a texel this clear: a gap
constexpr double kMapShaded = 0.4;       // ... this dark: under a cloud
constexpr double kLeastMapShare = 0.03;
constexpr uint32_t kMapStride = 8;       // texels compared: every 8th each way

void check_cloud_map(render::Gpu& gpu, const Targets& targets, const rt::CloudNoise& noise, Tally* tally)
{
    vk::RtSkySettings settings = sky_settings(true, false);
    settings.cloud_shadows = true;
    vk::set_rt_sky_settings(settings);
    draw_frame(gpu, targets, sky_pose()); // (the level's sky read for the settings)
    gpu.begin_scene();
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    draw_scene(gpu, sky_pose(), targets.width, targets.height);
    const uint64_t before = vk::cloud_maps_made();
    rt::opaque_view_drawn(view_drawn(sky_pose(), targets.width, targets.height));
    gpu.end_scene();
    tally->check(vk::cloud_maps_made() == before + 1, "  the clouds' shadow map made at the opaque world's end");
    std::vector<float> map;
    vk::CloudShadowMap made;
    bool read = false;
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        read = vk::read_cloud_shadow_map(state, &map, &made);
    }
    const vk::RtSkyFrame frame = vk::rt_sky_frame();
    tally->check(read && map.size() == static_cast<std::size_t>(rt::kCloudMapSize) * rt::kCloudMapSize,
                 "  the map read back");
    if (!read || map.empty()) {
        return;
    }
    const Vec3 light{core::at(made.light, 0), core::at(made.light, 1), core::at(made.light, 2)};
    tally->check(dot(light, to_sun()) > 0.99999, "  made toward the scene's light");
    const double rise = std::max(y_of(light), rt::kCloudMapLeastRise);
    const double width = 1.0 / static_cast<double>(core::at(made.place, 3));
    double worst = 0.0;
    int open = 0;
    int shaded = 0;
    for (std::size_t i = 0; i < map.size(); ++i) {
        const double value = core::at(map, i);
        open += value >= kMapOpen ? 1 : 0;
        shaded += value <= kMapShaded ? 1 : 0;
    }
    for (uint32_t y = kMapStride / 2; y < rt::kCloudMapSize; y += kMapStride) {
        for (uint32_t x = kMapStride / 2; x < rt::kCloudMapSize; x += kMapStride) {
            const double u = (x + 0.5) / rt::kCloudMapSize;
            const double v = (y + 0.5) / rt::kCloudMapSize;
            const double world_x = core::at(made.place, 0) + ((u - 0.5) * width);
            const double world_z = core::at(made.place, 2) + ((v - 0.5) * width);
            const double across_x =
                core::at(frame.offset, 0) + ((world_x - core::at(frame.camera, 0)) / rt::kGameUnitsPerMetre);
            const double across_z =
                core::at(frame.offset, 1) + ((world_z - core::at(frame.camera, 2)) / rt::kGameUnitsPerMetre);
            double depth = 0.0;
            for (uint32_t k = 0; k < rt::kCloudMapSamples; ++k) {
                const double h = rt::kCloudBase + ((k + 0.5) / rt::kCloudMapSamples * (rt::kCloudTop - rt::kCloudBase));
                const double t = (h - rt::kCloudBase) / rise;
                depth += rt::cloud_density(noise, {across_x + (x_of(light) * t), h, across_z + (z_of(light) * t)},
                                           frame.coverage, false);
            }
            depth *= rt::kCloudDensity * (rt::kCloudTop - rt::kCloudBase) / rt::kCloudMapSamples / rise;
            const double want = std::exp(-depth);
            worst = std::max(worst, std::abs(want - core::at(map, (static_cast<std::size_t>(y) * rt::kCloudMapSize) + x)));
        }
    }
    tally->check(worst <= kMostMapError,
                 text::format("  the map against the processor's transmittance (every 8th texel): worst %.4f", worst));
    const double count = static_cast<double>(map.size());
    tally->check(open / count >= kLeastMapShare && shaded / count >= kLeastMapShare,
                 text::format("  gaps (%.0f%% at least %.1f clear) and shade (%.0f%% at most %.1f) - the shafts' "
                              "columns and the clouds' shadows",
                              100.0 * open / count, kMapOpen, 100.0 * shaded / count, kMapShaded));
}

void run_clouds(render::Gpu& gpu, Tally* tally)
{
    text::print("the clouds:\n");
    vk::set_rt_sky_settings(sky_settings(true, false));
    Targets targets;
    tally->check(make_targets(gpu, kTargetWidth, kTargetHeight, false, &targets), "the targets made");
    rt::set_sky_capture({});
    tally->check(draw_frame(gpu, targets, sky_pose()) == 1, "a pass with rt_clouds=1");
    rt::CloudNoise noise;
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        tally->check(vk::read_cloud_noise(state, &noise), "the noise read back");
    }
    check_noise(noise, tally);
    check_gaps(noise, tally);
    check_curvature(tally);
    vk::RtSkyTexels march;
    vk::RtSkyTexels info;
    tally->check(read_sky(vk::RtSkyImage::kMarch, &march) && read_sky(vk::RtSkyImage::kMarchInfo, &info),
                 "the march read back");
    check_march(noise, march, info, tally);
    vk::RtSkyTexels first_history;
    read_sky(vk::RtSkyImage::kHistory, &first_history);
    check_steady(gpu, targets, info, tally);
    check_seeded(march, first_history, info, tally);
    check_turned(gpu, targets, tally);
    check_cloud_map(gpu, targets, noise, tally); // (added by the volumetric light)
    // the composite with clouds: no NaN
    std::vector<Rgb> colour;
    read_colour(targets, &colour);
    int bad = 0;
    for (const Rgb& pixel : colour) {
        bad += std::ranges::all_of(pixel, [](double value) { return std::isfinite(value); }) ? 0 : 1;
    }
    tally->check(bad == 0, "the composite with clouds: no NaN");
    vk::set_rt_sky_settings({});
    release_targets(gpu, targets);
}

// --- (added by the low sun's sky) the sky and the clouds with the sun low -----------------------------------------------

// A display colour's saturation ((max - min) / max of the exposed linear colour ^ 1 / 2.2).
double saturation_of(const Rgb& linear)
{
    std::array<double, 3> shown{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        core::at(shown, ch) = std::pow(std::max(core::at(linear, ch), 0.0), 1.0 / rt::kDisplayGamma);
    }
    const double most = std::max({core::at(shown, 0), core::at(shown, 1), core::at(shown, 2)});
    const double least = std::min({core::at(shown, 0), core::at(shown, 1), core::at(shown, 2)});
    return most > kTinyLuma ? (most - least) / most : 0.0;
}

// The sky-view table toward an elevation (degrees) and an azimuth from the sun's (degrees), the sun along +x.
Rgb sky_toward(const vk::AtmosphereTexels& view, const Vec3& sun, double elevation, double from_sun)
{
    const double up = elevation * kDegrees;
    const double heading = std::atan2(z_of(sun), x_of(sun)) + (from_sun * kDegrees);
    return sky_view_at(view, {std::cos(up) * std::cos(heading), std::sin(up), std::cos(up) * std::sin(heading)}, sun);
}

Vec3 sun_up(double degrees)
{
    const double e = degrees * kDegrees;
    constexpr double kSunX = 0.6; // (the sun's heading: x, z)
    constexpr double kSunZ = -0.8;
    return {std::cos(e) * kSunX, std::sin(e), std::cos(e) * kSunZ};
}

void run_low_sun(render::Gpu& gpu, Tally* tally)
{
    text::print("the sky with the sun low (the atmosphere alone, ozone in it):\n");
    // the sun's light reddened by the long path: at the ground and at the clouds
    const rt::Rgb ground10 = rt::sun_transmittance(10.0 * kDegrees, 256);
    const rt::Rgb ground3 = rt::sun_transmittance(3.0 * kDegrees, 256);
    const rt::Rgb clouds10 = rt::transmittance_to_top(
        {.radius = rt::kGroundRadius + (0.5 * (rt::kCloudBase + rt::kCloudTop)), .cosine = std::sin(10.0 * kDegrees)},
        256);
    constexpr double kLeastRedder10 = 2.0; // red over blue
    constexpr double kLeastRedder3 = 10.0;
    tally->check(core::at(ground10, 0) / core::at(ground10, 2) > kLeastRedder10 &&
                     core::at(ground3, 0) / core::at(ground3, 2) > kLeastRedder3 &&
                     core::at(clouds10, 0) / core::at(clouds10, 2) > kLeastRedder10,
                 text::format("the sun's light reddened: red / blue %.2f at 10 degrees up, %.1f at 3; %.2f at the "
                              "clouds at 10",
                              core::at(ground10, 0) / core::at(ground10, 2), core::at(ground3, 0) / core::at(ground3, 2),
                              core::at(clouds10, 0) / core::at(clouds10, 2)));
    // the anti-solar sky: paler with the sun 10 degrees up than at noon (the device's table)
    const auto anti_solar_saturation = [](const vk::AtmosphereTexels& view, const Vec3& sun) {
        double sum = 0.0;
        int count = 0;
        for (const double elevation : {5.0, 10.0, 20.0, 30.0, 40.0}) {
            for (const double from : {150.0, 165.0, 180.0}) {
                sum += saturation_of(sky_toward(view, sun, elevation, from));
                ++count;
            }
        }
        return sum / count;
    };
    vk::AtmosphereInput noon_input;
    noon_input.sun = floats(sun_up(71.0));
    vk::AtmosphereTexels noon;
    vk::AtmosphereInput low_input;
    low_input.sun = floats(sun_up(10.0));
    vk::AtmosphereTexels low;
    const bool read = view_for(noon_input, &noon) && view_for(low_input, &low);
    const double noon_saturation = read ? anti_solar_saturation(noon, sun_up(71.0)) : 0.0;
    const double low_saturation = read ? anti_solar_saturation(low, sun_up(10.0)) : 1.0;
    constexpr double kPaler = 0.85; // at most this share of noon's
    tally->check(read && low_saturation < noon_saturation * kPaler,
                 text::format("  away from the sun, 5 - 40 degrees up: saturation %.3f with the sun 10 degrees up, "
                              "%.3f at noon",
                              low_saturation, noon_saturation));
    // three degrees under the horizon: the Earth's shadow (blue-grey, darker) under the Belt of Venus (pink, brighter)
    vk::AtmosphereInput dusk_input;
    dusk_input.sun = floats(sun_up(-3.0));
    vk::AtmosphereTexels dusk;
    const bool dusk_read = view_for(dusk_input, &dusk);
    Rgb shadow{};
    Rgb belt{};
    for (const double from : {160.0, 170.0, 180.0}) {
        for (const double elevation : {1.0, 2.0, 3.0}) {
            const Rgb colour = sky_toward(dusk, sun_up(-3.0), elevation, from);
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(shadow, ch) += core::at(colour, ch);
            }
        }
        for (const double elevation : {9.0, 12.0, 15.0}) {
            const Rgb colour = sky_toward(dusk, sun_up(-3.0), elevation, from);
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(belt, ch) += core::at(colour, ch);
            }
        }
    }
    const double shadow_blue = core::at(shadow, 2) / std::max(core::at(shadow, 0), kTinyLuma);
    const double belt_blue = core::at(belt, 2) / std::max(core::at(belt, 0), kTinyLuma);
    tally->check(dusk_read && shadow_blue > belt_blue && belt_blue < 1.0 && luma(belt) > luma(shadow),
                 text::format("  the sun 3 degrees down, away from it: the Earth's shadow 1 - 3 degrees up (blue / red "
                              "%.2f) darker than the Belt of Venus over it at 9 - 15 (blue / red %.2f, luma x %.2f)",
                              shadow_blue, belt_blue, luma(belt) / std::max(luma(shadow), kTinyLuma)));
    // the clouds with the sun 10 degrees up, seen toward it: their light warm (their sun side) - with the sun high,
    // whiter
    const auto cloud_warmth = [&gpu, tally](double sun_degrees) {
        Targets targets;
        make_targets(gpu, kTargetWidth, kTargetHeight, false, &targets);
        const Vec3 ahead = normalised({x_of(to_sun()), 0.0, z_of(to_sun())});
        const double e = sun_degrees * kDegrees;
        drawn_sun() = {x_of(ahead) * std::cos(e), std::sin(e), z_of(ahead) * std::cos(e)};
        vk::set_rt_sky_settings(sky_settings(true, false));
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(gpu, targets, sky_pose());
        }
        vk::RtSkyTexels march;
        vk::RtSkyTexels info;
        Rgb sum{};
        if (read_sky(vk::RtSkyImage::kMarch, &march) && read_sky(vk::RtSkyImage::kMarchInfo, &info)) {
            for (std::size_t i = 0; i < march.texels.size(); ++i) {
                const std::array<float, 4>& texel = core::at(march.texels, i);
                if (core::at(core::at(info.texels, i), 1) > kHalfF && core::at(texel, 3) < kCloudy) {
                    for (std::size_t ch = 0; ch < 3; ++ch) {
                        core::at(sum, ch) += core::at(texel, ch);
                    }
                }
            }
        }
        drawn_sun() = to_sun();
        vk::set_rt_sky_settings({});
        release_targets(gpu, targets);
        tally->check(luma(sum) > 0.0, text::format("  clouds marched with the sun %.0f degrees up", sun_degrees));
        return core::at(sum, 0) / std::max(core::at(sum, 2), kTinyLuma);
    };
    const double warm10 = cloud_warmth(10.0);
    const double warm45 = cloud_warmth(45.0);
    constexpr double kLeastWarm = 1.1; // red over blue
    tally->check(warm10 > kLeastWarm && warm10 > warm45,
                 text::format("  the clouds toward the sun 10 degrees up warm: red / blue %.2f (%.2f with it 45 up)",
                              warm10, warm45));
}

// --- 5. off ------------------------------------------------------------------------------------------------------------

void run_off(render::Gpu& gpu, Tally* tally)
{
    text::print("rt_sky=0:\n");
    vk::set_rt_sky_settings({});
    tally->check(!rt::sky_replacement().on && !rt::sky_capture_wanted(),
                 "render_pc not asked to replace or capture the sky");
    Targets targets;
    make_targets(gpu, kTargetWidth, kTargetHeight, false, &targets);
    const uint64_t before = vk::rt_sky_passes();
    gpu.begin_scene();
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth, kClearColour, 1.0F, 0);
    draw_scene(gpu, sky_pose(), kTargetWidth, kTargetHeight);
    rt::sky_view_drawn(view_drawn(sky_pose(), kTargetWidth, kTargetHeight)); // (nobody listens)
    gpu.end_scene();
    tally->check(vk::rt_sky_passes() == before, "no pass");
    release_targets(gpu, targets);
}

// --- 8. the sky-seen step (round REMASTER4) ---------------------------------------------------------------------------

// Nothing is drawn: every pixel a sky sample, and the step's rays alone decide. Columns of surfaces registered with the
// ray tracing, each on its own bundle of the eye's rays (the eye at kSeenEye looking down -z; a column's quads scaled to
// their distance, so one ray crosses them all):
//   back first        a one-sided solid quad's back                                       - the sky (the draws cull it)
//   front then back   a blended quad (0.9 covered) facing the eye, a one-sided back behind  - no sky
//   crack             a one-sided solid quad's front                                      - no sky
//   open window       the blended quad alone                                              - the sky
//   thin pane         a blended quad 0.3 covered, a one-sided back behind                 - the sky
//   back, then both   a culled back before the blended quad and the back behind it        - no sky
//   two-sided back    a solid quad drawn without culling, seen from its back              - no sky
struct SeenMesh {
    render::GpuVertexBuffer* vertices = nullptr;
    rt::MeshId id = 0;
    rt::MaterialId material = 0;
    uint32_t flags = 0;
};
constexpr Vec3 kSeenEye{0.0, 100.0, 400.0};
constexpr Vec3 kSeenAt{0.0, 100.0, 0.0};
constexpr uint32_t kSeenFvf = 0x142; // XYZ | DIFFUSE | TEX1
constexpr uint32_t kSeenStride = 24; // the position, the colour at 12, the uv at 16
constexpr double kSeenHalfHeight = 60.0;
constexpr double kSeenColumnWidth = 44.0;
constexpr int kSeenFrames = 6; // (the meshes' structures are built over the first frames)
constexpr int kSeenBlockX = 3;
constexpr int kSeenBlockY = 16;
constexpr uint32_t kBlendFixedAlpha = 6; // (the game's blend mode: blended over what is behind by the pass's fixed alpha)
enum class SeenKind : uint8_t { kSolid, kSolidTwoSided, kBlended90, kBlended30 };
struct SeenQuad {
    int column = 0;
    double z = 0.0;
    bool toward_eye = false; // its front ((b - a) x (c - a) x kFrontFaceSign) toward the eye
    SeenKind kind = SeenKind::kSolid;
};
struct SeenColumn {
    const char* name = "";
    bool sky = false;
};
constexpr std::array<SeenColumn, 7> kSeenColumns{{{.name = "back first", .sky = true},
                                                  {.name = "front then back", .sky = false},
                                                  {.name = "crack", .sky = false},
                                                  {.name = "open window", .sky = true},
                                                  {.name = "thin pane", .sky = true},
                                                  {.name = "back, then both", .sky = false},
                                                  {.name = "two-sided back", .sky = false}}};
constexpr double kSeenNear = 100.0;
constexpr double kSeenMiddle = 50.0;
constexpr std::array<SeenQuad, 11> kSeenQuads{{
    {.column = 0, .z = 0.0, .toward_eye = false, .kind = SeenKind::kSolid},
    {.column = 1, .z = kSeenMiddle, .toward_eye = true, .kind = SeenKind::kBlended90},
    {.column = 1, .z = 0.0, .toward_eye = false, .kind = SeenKind::kSolid},
    {.column = 2, .z = 0.0, .toward_eye = true, .kind = SeenKind::kSolid},
    {.column = 3, .z = kSeenMiddle, .toward_eye = true, .kind = SeenKind::kBlended90},
    {.column = 4, .z = kSeenMiddle, .toward_eye = true, .kind = SeenKind::kBlended30},
    {.column = 4, .z = 0.0, .toward_eye = false, .kind = SeenKind::kSolid},
    {.column = 5, .z = kSeenNear, .toward_eye = false, .kind = SeenKind::kSolid},
    {.column = 5, .z = kSeenMiddle, .toward_eye = true, .kind = SeenKind::kBlended90},
    {.column = 5, .z = 0.0, .toward_eye = false, .kind = SeenKind::kSolid},
    {.column = 6, .z = 0.0, .toward_eye = false, .kind = SeenKind::kSolidTwoSided},
}};
// a column's middle at the plane z = 0
double seen_column_x(int column)
{
    return (static_cast<double>(column) - (kHalf * static_cast<double>(kSeenColumns.size() - 1))) * (kSeenColumnWidth + 12.0);
}

bool make_seen_mesh(render::Gpu& gpu, const SeenQuad& quad, SeenMesh* mesh)
{
    const double scale = (z_of(kSeenEye) - quad.z) / z_of(kSeenEye);
    const double x0 = (seen_column_x(quad.column) - (kHalf * kSeenColumnWidth)) * scale;
    const double x1 = (seen_column_x(quad.column) + (kHalf * kSeenColumnWidth)) * scale;
    const double y0 = y_of(kSeenEye) - (kSeenHalfHeight * scale);
    const double y1 = y_of(kSeenEye) + (kSeenHalfHeight * scale);
    // (a, b, c anticlockwise seen from +z: (b - a) x (c - a) toward +z, the eye's side)
    std::array<Vec3, 6> corners{{{x0, y0, quad.z}, {x1, y0, quad.z}, {x1, y1, quad.z},
                                 {x0, y0, quad.z}, {x1, y1, quad.z}, {x0, y1, quad.z}}};
    if (quad.toward_eye != (rt::kFrontFaceSign > 0.0F)) {
        std::swap(core::at(corners, 1), core::at(corners, 2));
        std::swap(core::at(corners, 4), core::at(corners, 5));
    }
    std::vector<uint8_t> bytes(corners.size() * kSeenStride);
    for (std::size_t k = 0; k < corners.size(); ++k) {
        const std::array<float, 3> position = floats(core::at(corners, k));
        std::memcpy(&core::at(bytes, k * kSeenStride), position.data(), sizeof(position));
        const uint32_t grey = 0x80808080U;
        std::memcpy(&core::at(bytes, (k * kSeenStride) + 12), &grey, sizeof(grey));
    }
    void* data = nullptr;
    if (gpu.create_vertex_buffer(static_cast<uint32_t>(bytes.size()), 0, kSeenFvf, value::kPoolDefault, &mesh->vertices) !=
            value::kResultOk ||
        gpu.lock_vertex_buffer(mesh->vertices, 0, 0, &data, 0) != value::kResultOk) {
        return false;
    }
    std::memcpy(data, bytes.data(), bytes.size());
    if (gpu.unlock_vertex_buffer(mesh->vertices) != value::kResultOk) {
        return false;
    }
    rt::Geometry geometry;
    geometry.vertices = mesh->vertices;
    geometry.vertex_stride = kSeenStride;
    geometry.vertex_count = static_cast<uint32_t>(corners.size());
    geometry.uv_offset = 16;
    geometry.uv_format = rt::kUvFloat2;
    geometry.colour_offset = 12;
    geometry.colour_format = rt::kColourA8R8G8B8;
    mesh->id = rt::next_mesh_id();
    rt::ray_tracing()->add_mesh(mesh->id, geometry);
    mesh->material = rt::next_material_id();
    rt::Material surface;
    const bool blended = quad.kind == SeenKind::kBlended90 || quad.kind == SeenKind::kBlended30;
    if (blended) {
        surface.blend = kBlendFixedAlpha;
        surface.colour = {1.0F, 1.0F, 1.0F, quad.kind == SeenKind::kBlended90 ? 0.9F : 0.3F};
        surface.flags = rt::kTransparent;
        mesh->flags = rt::kTransparent | rt::kWorld;
    } else {
        surface.flags = rt::kOpaque | (quad.kind == SeenKind::kSolidTwoSided ? rt::kTwoSided : 0U);
        mesh->flags = rt::kOpaque | rt::kCastsShadow | rt::kWorld;
    }
    rt::ray_tracing()->set_material(mesh->material, surface);
    return true;
}

// A frame with nothing drawn: the depth empty everywhere, the instances `meshes` in the frame's scene.
void draw_seen_frame(render::Gpu& gpu, const Targets& targets, std::span<const SeenMesh> meshes, uint64_t frame)
{
    rt::FrameRecord& record = rt::frame_record();
    record = rt::FrameRecord{};
    record.frame = frame;
    for (const SeenMesh& mesh : meshes) {
        record.instances.push_back({.mesh = mesh.id,
                                    .material = mesh.material,
                                    .flags = mesh.flags,
                                    .object_to_world = {{{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
                                    .light = rt::kNoObjectLight,
                                    .water = rt::kNoWaterSurface});
    }
    gpu.begin_scene();
    rt::ray_tracing()->begin_frame(record);
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    gpu.set_viewport({.x = 0, .y = 0, .width = targets.width, .height = targets.height, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, kClearColour, 1.0F, 0);
    const std::array<float, 3> toward = floats(drawn_sun());
    rt::set_sun_override(&toward);
    rt::sky_view_drawn(view_drawn({.eye = kSeenEye, .at = kSeenAt}, targets.width, targets.height));
    gpu.end_scene();
}

void run_seen(render::Gpu& gpu, Tally* tally)
{
    text::print("the sky-seen step (no sky behind a surface the draws show):\n");
    if (!vk::backend().context.ray_tracing_enabled() || rt::ray_tracing() == nullptr) {
        text::print("  this device has no ray queries - not checked\n");
        return;
    }
    vk::set_rt_sky_settings(sky_settings(false, true));
    Targets targets;
    tally->check(make_targets(gpu, kTargetWidth, kTargetHeight, true, &targets), "the targets made");
    std::vector<SeenMesh> meshes(kSeenQuads.size());
    bool made = true;
    for (std::size_t k = 0; k < kSeenQuads.size(); ++k) {
        made = made && make_seen_mesh(gpu, core::at(kSeenQuads, k), &core::at(meshes, k));
    }
    tally->check(made, text::format("%zu quads registered with the ray tracing", meshes.size()));
    uint64_t frame = 0;
    // the sky alone (an empty scene), then the scene
    for (int k = 0; k < kSeenFrames; ++k) {
        draw_seen_frame(gpu, targets, {}, ++frame);
    }
    std::vector<Rgb> open;
    const bool read_open = read_colour(targets, &open);
    for (int k = 0; k < kSeenFrames; ++k) {
        draw_seen_frame(gpu, targets, meshes, ++frame);
    }
    std::vector<Rgb> seen;
    tally->check(read_open && read_colour(targets, &seen), "both pictures read back");
    const auto column_pixel = [](int column) {
        return static_cast<int>(std::lround((kHalf * kTargetWidth) *
                                            (1.0 + (seen_column_x(column) / (z_of(kSeenEye) * kHalfFovTan)))));
    };
    for (std::size_t column = 0; column < kSeenColumns.size() && seen.size() == open.size() && !seen.empty(); ++column) {
        int sky = 0;
        int black = 0;
        int pixels = 0;
        double brightest = 0.0;
        const int centre = column_pixel(static_cast<int>(column));
        for (int y = static_cast<int>(kTargetHeight / 2) - kSeenBlockY; y <= static_cast<int>(kTargetHeight / 2) + kSeenBlockY; ++y) {
            for (int x = centre - kSeenBlockX; x <= centre + kSeenBlockX; ++x) {
                const std::size_t pixel = (static_cast<std::size_t>(y) * kTargetWidth) + static_cast<std::size_t>(x);
                const Rgb& got = core::at(seen, pixel);
                ++pixels;
                sky += got == core::at(open, pixel) ? 1 : 0;
                black += luma(got) == 0.0 ? 1 : 0;
                brightest = std::max(brightest, luma(core::at(open, pixel)));
            }
        }
        const SeenColumn& want = core::at(kSeenColumns, column);
        tally->check(brightest > 0.0 && (want.sky ? sky == pixels : black == pixels),
                     text::format("  %s: %s (%d of %d pixels the sky's, %d black)", want.name,
                                  want.sky ? "the sky" : "no sky", sky, pixels, black));
    }
    // between the columns and over them: the sky
    int outside_changed = 0;
    for (std::size_t x = 0; x < kTargetWidth && seen.size() == open.size() && !seen.empty(); ++x) {
        for (const std::size_t y : {std::size_t{4}, static_cast<std::size_t>(kTargetHeight) - 5}) {
            const std::size_t pixel = (y * kTargetWidth) + x;
            outside_changed += core::at(seen, pixel) == core::at(open, pixel) ? 0 : 1;
        }
    }
    tally->check(outside_changed == 0, text::format("  the rows over and under the quads the sky's (%d changed)", outside_changed));
    rt::frame_record() = rt::FrameRecord{};
    for (SeenMesh& mesh : meshes) {
        if (mesh.id != 0) {
            rt::ray_tracing()->remove_mesh(mesh.id);
            rt::ray_tracing()->remove_material(mesh.material);
        }
        if (mesh.vertices != nullptr) {
            gpu.release_vertex_buffer(mesh.vertices);
        }
    }
    vk::set_rt_sky_settings({});
    release_targets(gpu, targets);
}

void run_perf(render::Gpu& gpu)
{
    text::print("the cost at %u x %u:\n", kPerfWidth, kPerfHeight);
    vk::set_rt_sky_settings(sky_settings(true, true));
    Targets targets;
    make_targets(gpu, kPerfWidth, kPerfHeight, true, &targets);
    for (const unsigned quality : {1U, 0U, 2U}) {
        for (const bool clouds : {false, true}) {
            if (!clouds && quality != 1) {
                continue; // (the sky alone is the same at every quality)
            }
            vk::RtSkySettings settings = sky_settings(clouds, true);
            settings.quality = quality;
            vk::set_rt_sky_settings(settings);
            // (each frame's work finished: its timestamps read 8 passes later - the warm-up's left out)
            vk::RtSkyTiming before = vk::rt_sky_timing();
            for (int frame = 0; frame < kPerfFrames; ++frame) {
                draw_frame(gpu, targets, frame % 2 == 0 ? sky_pose() : turned_pose());
                vk::Backend& state = vk::backend();
                const std::scoped_lock lock(state.mutex);
                vk::finish_work(state);
                if (frame == kPerfWarmUp) {
                    before = vk::rt_sky_timing();
                }
            }
            {
                vk::Backend& state = vk::backend();
                const std::scoped_lock lock(state.mutex);
                vk::finish_work(state);
            }
            draw_frame(gpu, targets, sky_pose());
            const vk::RtSkyTiming after = vk::rt_sky_timing();
            const auto samples = static_cast<double>(after.samples - before.samples);
            if (samples < 1.0) {
                text::print("  no timing\n");
                continue;
            }
            std::array<double, 3> parts{};
            for (std::size_t i = 0; i < 3; ++i) {
                core::at(parts, i) = (core::at(after.milliseconds, i) - core::at(before.milliseconds, i)) / samples;
            }
            text::print("  %s, quality %u: %.3f ms - clouds %.3f, temporal %.3f, composite %.3f (%.0f passes timed)\n",
                        clouds ? "clouds" : "sky alone", quality,
                        core::at(parts, 0) + core::at(parts, 1) + core::at(parts, 2), core::at(parts, 0),
                        core::at(parts, 1), core::at(parts, 2), samples);
        }
    }
    vk::set_rt_sky_settings({});
    release_targets(gpu, targets);
}

// --- pictures (--pictures <folder>: no checks) --------------------------------------------------------------------------

// A 24-bit .bmp of display-referred colours (rows bottom up).
bool write_bmp(const std::string& path, const std::vector<Rgb>& pixels, uint32_t width, uint32_t height)
{
    constexpr uint32_t kHeaderBytes = 54;
    constexpr uint32_t kInfoBytes = 40;
    constexpr uint16_t kBits = 24;
    // (the header's fields' places)
    constexpr std::size_t kFileSizeAt = 2;
    constexpr std::size_t kDataAt = 10;
    constexpr std::size_t kInfoAt = 14;
    constexpr std::size_t kWidthAt = 18;
    constexpr std::size_t kHeightAt = 22;
    constexpr std::size_t kPlanesAt = 26;
    constexpr std::size_t kBitsAt = 28;
    const uint32_t row = ((width * 3) + 3) & ~3U;
    std::vector<uint8_t> bytes(kHeaderBytes + (static_cast<std::size_t>(row) * height), 0);
    const auto put32 = [&bytes](std::size_t at, uint32_t value) {
        for (std::size_t i = 0; i < 4; ++i) {
            core::at(bytes, at + i) = static_cast<uint8_t>(value >> (kBitsPerByte * i));
        }
    };
    core::at(bytes, 0) = 'B';
    core::at(bytes, 1) = 'M';
    put32(kFileSizeAt, static_cast<uint32_t>(bytes.size()));
    put32(kDataAt, kHeaderBytes);
    put32(kInfoAt, kInfoBytes);
    put32(kWidthAt, width);
    put32(kHeightAt, height);
    core::at(bytes, kPlanesAt) = 1;
    core::at(bytes, kBitsAt) = static_cast<uint8_t>(kBits);
    for (uint32_t line = 0; line < height; ++line) {
        for (uint32_t column = 0; column < width; ++column) {
            const Rgb& colour = core::at(pixels, (static_cast<std::size_t>(height - 1 - line) * width) + column);
            const std::size_t at =
                kHeaderBytes + (static_cast<std::size_t>(line) * row) + (static_cast<std::size_t>(column) * 3);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                core::at(bytes, at + channel) =
                    static_cast<uint8_t>(std::lround(std::clamp(core::at(colour, 2 - channel), 0.0, 1.0) * kByteMax));
            }
        }
    }
    std::ofstream file(path, std::ios::binary);
    const std::vector<char> chars(bytes.begin(), bytes.end());
    file.write(chars.data(), static_cast<std::streamsize>(chars.size()));
    return file.good();
}

void run_pictures(render::Gpu& gpu, const Options& options)
{
    constexpr uint32_t kWidth = 960;
    constexpr uint32_t kHeight = 540;
    constexpr int kSettle = 40; // frames (the temporal pass converged)
    constexpr double kHigh = 1500.0;
    constexpr double kLow = 60.0;
    struct Shot {
        const char* name = "";
        Pose pose;
    };
    const std::array<Shot, 5> shots{{
        {.name = "high_sun", .pose = {.eye = {0.0, kHigh, 0.0}, .at = {-300.0, kHigh + 40.0, -1000.0}}},
        {.name = "high_away", .pose = {.eye = {0.0, kHigh, 0.0}, .at = {300.0, kHigh + 40.0, 1000.0}}},
        {.name = "high_side", .pose = {.eye = {0.0, kHigh, 0.0}, .at = {1000.0, kHigh + 250.0, 0.0}}},
        {.name = "low_up", .pose = {.eye = {0.0, kLow, 400.0}, .at = {1000.0, kLow + 1200.0, 700.0}}},
        {.name = "horizon", .pose = {.eye = {0.0, kHigh, 0.0}, .at = {1000.0, kHigh - 30.0, -400.0}}},
    }};
    constexpr std::array<float, 3> kCoverages{0.3F, 0.5F, 0.7F};
    std::vector<float> coverages{options.coverage};
    if (options.coverage < 0.0F) {
        coverages.assign(kCoverages.begin(), kCoverages.end());
    }
    Targets targets;
    make_targets(gpu, kWidth, kHeight, false, &targets);
    // (a painted sky captured: the clouds' share read from it)
    render::GpuTexture* texture = capture_texture(gpu, painted_sky());
    constexpr uint64_t kPictureSerial = 201;
    rt::set_sky_capture({.texture = texture, .face_size = kFace, .serial = kPictureSerial, .scene = 3, .clear = {}});
    for (const float coverage : coverages) {
        vk::RtSkySettings settings = sky_settings(true, false);
        settings.coverage = coverage;
        settings.quality = 2;
        vk::set_rt_sky_settings(settings);
        for (const Shot& shot : shots) {
            for (int frame = 0; frame < kSettle; ++frame) {
                draw_frame(gpu, targets, shot.pose);
            }
            std::vector<Rgb> colour;
            read_colour(targets, &colour);
            const std::string path = text::format("%s/%s_%02d.bmp", options.pictures.c_str(), shot.name,
                                                  static_cast<int>(std::lround(static_cast<double>(coverage) * 100.0)));
            text::print("  %s: %s\n", path.c_str(), write_bmp(path, colour, kWidth, kHeight) ? "written" : "FAILED");
        }
    }
    vk::set_rt_sky_settings({});
    rt::set_sky_capture({});
    release_targets(gpu, targets);
    if (texture != nullptr) {
        gpu.release_texture(texture);
    }
}

// --- the device --------------------------------------------------------------------------------------------------------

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
    vk::set_context_options({.validation = options.validation,
                             .device_index = options.device,
                             .on_message = print_line,
                             .ray_tracing = true}, // (round REMASTER4: the sky-seen step's rays; without them it is not checked)
                            window);
    // (on before the device: its depth surfaces are made samplable)
    vk::set_rt_sky_settings(sky_settings(true, false));
    render::GpuContext& context = vk::gpu_context();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return false;
    }
    const vk::Backend& state = vk::backend();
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
        return false;
    }
    context.mark_ready();
    text::print("device: %s\n", context.adapter().description.data());
    return true;
}

int run(const Options& options, SDL_Window* window)
{
    if (!open_device(options, window)) {
        return vk::loader_version() == 0 ? 2 : 1;
    }
    Tally tally;
    render::Gpu& gpu = vk::gpu();
    if (!options.pictures.empty()) {
        run_pictures(gpu, options);
        vk::set_rt_sky_settings({});
        rt::set_sun_override(nullptr);
        {
            vk::Backend& state = vk::backend();
            const std::scoped_lock lock(state.mutex);
            vk::finish_work(state);
        }
        vk::gpu_context().shutdown();
        return 0;
    }
    run_atmosphere(gpu, &tally);
    run_time_of_day(gpu, &tally); // (added by the time of day)
    run_level(gpu, &tally);
    run_composite(gpu, false, &tally);
    run_composite(gpu, true, &tally);
    run_clouds(gpu, &tally);
    run_low_sun(gpu, &tally); // (added by the low sun's sky)
    run_off(gpu, &tally);
    if (options.perf) {
        run_perf(gpu);
    }
    run_seen(gpu, &tally); // (round REMASTER4; last: it leaves the frame a scene)
    vk::set_rt_sky_settings({});
    rt::set_sun_override(nullptr);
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
    set_log_listener([](const char* line) { text::print("  log: %s\n", line); });
    const Options options = read_options(std::span(argv, static_cast<size_t>(argc)));
    text::print("thug2_vulkan_rt_sky_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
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
        SDL_CreateWindow("thug2 Vulkan sky check", kWindowWidth, kWindowHeight, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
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
