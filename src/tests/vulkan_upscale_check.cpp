// NOT ORIGINAL - thug2_vulkan_upscale_check.exe: the Vulkan Gpu's upscaling (gpu_vulkan/vulkan_upscale.h, its motion
// vectors gpu_vulkan/vulkan_motion.h) tried on this machine.
//
// The frames are made as render_pc's draw_viewport makes them: rt::view_scale() read, the world drawn into the
// viewport's scaled part with the projection jittered (rt::jitter_projection), rt::view_begins / opaque_view_drawn /
// world_view_drawn told, then presented.
//   - The jitter: the Halton (2, 3) offsets, in -0.5 - 0.5, their cycle's length, their mean near the pixel's centre.
//   - Motion vectors: a ground square that doesn't move (key 0), a quad that moves and turns between two frames (its
//     key's world transform), a "skinned" quad whose vertices the processor writes over the last in one buffer, for
//     two bodies a frame, as the game's skinned meshes (round BODYMOTION), the sky (no draw: from the depth) - the camera moved too. Every
//     clear-cut pixel's motion (the preparation pass's output, what the provider is given) against the processor's: the
//     pixel's ray through the jittered camera, the point it hits, where that point was the frame before (its object's
//     old transform or old vertices) seen by the old camera without jitter. Within 0.02 pixels.
//   - The upscaler on a still scene of thin bars: after 48 frames its output (the whole target) against a 4x4
//     supersampled render at the output's size (PSNR, noted); the jitter's sign handed over the other way does worse;
//     the output has no NaN and covers the output; two runs from a reset give the same bytes (FSR).
//   - DLSS (--dlss, an NVIDIA RTX device): the same round trip - it runs, the output is the right size, no NaN.
//   - (round RX) Ray Reconstruction (--dlss, where the device has it) given a still lit floor (a checker of albedos, its
//     guides) at the camera's middle grey, 2.8 and 6 stops under: its floor's mean within 3 % of its input's; an emitter
//     at 65 504 beside it: finite, over white, the floor kept. --rr-probe also prints the floor's out / in over noise,
//     emitters' sizes and values and pre-exposure steps and drifts (what moves it). (Round AE) 40 small emitters while
//     the pre-exposure drifts 0.1 % a frame: the frame's light and the emitters' surroundings' out / in within 2 % of the
//     same scene held still; --rr-probe prints the frame's and the emitters' out / in too. (Round DD) A transparency
//     layer of the drawn size: its square shown at its place and not again at its drawn coordinates; one of the
//     output's size isn't given. (Round NOBIAS2) --rr-probe also: emitters 1 - 2 px wide, lit in every frame or one in
//     four (smaller than a pixel under the jitter), given in the colour, in the transparency layer or with the
//     bias-current-colour hint - what Ray Reconstruction keeps of small bright lights seen directly. (Round SUBPIX) And
//     SPLAT: the emitters as the game now gives a lamp smaller than a few pixels (vulkan_restir_di.cpp's splat pass) -
//     their flux in the transparency layer every frame, a Gaussian of half a pixel round their place in the jittered
//     frame, the floor under them in the colour. (Round RRLAYER) A see-through net over the floor, drawn at each frame's
//     jitter: in the colour with its material in the albedo guide its pixels move within 2 x the floor's alone; --rr-net
//     prints its deviation, sharpness and mean by route - in the transparency layer as drawn or resolved over the jitter,
//     in the colour with the albedo guide blended or the floor's, with its reactive share - over a still and a noisy floor.
//   - (round RR1) The one decision about who denoises a view's light (vulkan_upscale.h ray_reconstruction_active, read
//     inside the view by a listener; vulkan_denoise.h denoiser_takes_layer): the rule's table; FSR, and DLSS without Ray
//     Reconstruction, with denoiser=ours, on the provider's first view (drawn before the scale), on a view drawn whole
//     while the scale is asked (a split view), after the upscaler is turned off: not Ray Reconstruction's - our
//     denoiser's under auto. DLSS with Ray Reconstruction on its own view: Ray Reconstruction's, under auto and rr.
//   thug2_vulkan_upscale_check [--device N] [--display N] [--no-validation] [--dlss] [--rr-probe] [--rr-net] [--quality ...]
//                              [--save <folder>] (the round trip's pictures as .ppm)
// Exit code: 0 when every check passed, 1 when one failed, 2 when this machine has no Vulkan or no upscaler for it.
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
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/parse_number.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/draft/relit_data.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_denoise.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "gpu_vulkan/vulkan_rt_sky.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "platform/run_log.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

using render::GpuSurface;
namespace value = render::gpu_value;
using Vec3 = std::array<double, 3>;
constexpr std::size_t kMatrixFloats = 16; // (4 x 4)
using Matrix = std::array<double, kMatrixFloats>; // D3D's row vectors: v' = v M

constexpr uint32_t kWidth = 640;
constexpr uint32_t kHeight = 360;
constexpr uint32_t kSuper = 4; // (the reference's samples a side)
constexpr int kBitsPerByte = 8;
constexpr uint32_t kFvf = 0x042; // XYZ | DIFFUSE
constexpr uint32_t kSkyColour = 0xFF6080A0;
constexpr std::size_t kPixelBytes = 4;
constexpr double kNearZ = 2.0;
constexpr double kFarZ = 4000.0;
constexpr double kHalfFovTan = 0.6;
constexpr uint64_t kMoverKey = 77;
constexpr uint64_t kSkinKey = 99;
constexpr uint64_t kOtherSkinKey = 100;
constexpr int kStillFrames = 48;
constexpr double kMotionTolerancePixels = 0.02;
constexpr double kAxisSlack = 0.2;

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
    bool dlss = false;
    bool grid = false;
    bool rr_probe = false;
    bool rr_net = false; // (round RRLAYER)
    std::string quality = "quality";
    std::string save;
};

Options read_options(std::span<char*> arguments)
{
    Options options;
    for (size_t i = 1; i < arguments.size(); ++i) {
        const std::string_view argument = core::at(arguments, i);
        const bool has_value = i + 1 < arguments.size();
        if (argument == "--no-validation") {
            options.validation = false;
        } else if (argument == "--dlss") {
            options.dlss = true;
        } else if (argument == "--rr-probe") {
            options.rr_probe = true;
        } else if (argument == "--rr-net") {
            options.rr_net = true;
        } else if (argument == "--grid") {
            options.grid = true;
        } else if (argument == "--device" && has_value) {
            options.device = text::to_int(core::at(arguments, ++i));
        } else if (argument == "--display" && has_value) {
            options.display = text::to_int(core::at(arguments, ++i));
        } else if (argument == "--quality" && has_value) {
            options.quality = core::at(arguments, ++i);
        } else if (argument == "--save" && has_value) {
            options.save = core::at(arguments, ++i);
        }
    }
    return options;
}

int& validation_messages()
{
    static int count = 0;
    return count;
}

// The validation layer's messages about the vendor libraries' own work - AMD FSR's shaders declare 32-bit formats for
// internal images it makes 16-bit (its variables are named rw_...); NVIDIA NGX's copies into and layouts of its own
// resources (nv.ngx... / nv.sl...) - inside the signed DLLs, nothing this code hands them. Counted apart.
int& library_messages()
{
    static int count = 0;
    return count;
}

void print_line(const std::string& line)
{
    if (line.starts_with("validation ")) {
        // (FSR's shaders' format warnings; NVIDIA's NGX / Streamline's own objects - named nv.ngx... / nv.sl... - in
        // their own passes; the layer's notes that it stops repeating a message)
        const bool fsr = line.find("variable \"rw_") != std::string::npos && line.find("Format operand") != std::string::npos;
        const bool nvidia = line.find("[nv.ngx.") != std::string::npos || line.find("[nv.sl.") != std::string::npos;
        if (line.find("This VUID has now been reported") != std::string::npos) {
            return;
        }
        if (fsr || nvidia) {
            ++library_messages();
        } else {
            ++validation_messages();
        }
    }
    text::print("  %s\n", line.c_str());
}

// The renderer's log lines (get_log): printed as they come (the upscaler says which provider runs and why not).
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

// --- matrices -------------------------------------------------------------------------------------------------------

constexpr std::size_t kSide = 4;          // (a matrix's rows and columns)
constexpr std::size_t kAugmented = 2 * kSide;

double& cell(Matrix& matrix, std::size_t row, std::size_t column) { return core::at(matrix, (row * kSide) + column); }
double cell(const Matrix& matrix, std::size_t row, std::size_t column)
{
    return core::at(matrix, (row * kSide) + column);
}

Matrix identity()
{
    Matrix matrix{};
    for (std::size_t index = 0; index < kSide; ++index) {
        cell(matrix, index, index) = 1.0;
    }
    return matrix;
}

Matrix multiply(const Matrix& left, const Matrix& right)
{
    Matrix product{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            double sum = 0.0;
            for (std::size_t term = 0; term < kSide; ++term) {
                sum += cell(left, row, term) * cell(right, term, column);
            }
            cell(product, row, column) = sum;
        }
    }
    return product;
}

Matrix inverse(const Matrix& matrix)
{
    std::array<std::array<double, kAugmented>, kSide> rows{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            core::at(core::at(rows, row), column) = cell(matrix, row, column);
        }
        core::at(core::at(rows, row), kSide + row) = 1.0;
    }
    for (std::size_t column = 0; column < kSide; ++column) {
        std::size_t pivot = column;
        for (std::size_t row = column + 1; row < kSide; ++row) {
            if (std::fabs(core::at(core::at(rows, row), column)) > std::fabs(core::at(core::at(rows, pivot), column))) {
                pivot = row;
            }
        }
        std::swap(core::at(rows, pivot), core::at(rows, column));
        const double lead = core::at(core::at(rows, column), column);
        for (double& value : core::at(rows, column)) {
            value /= lead;
        }
        for (std::size_t row = 0; row < kSide; ++row) {
            if (row != column) {
                const double factor = core::at(core::at(rows, row), column);
                for (std::size_t term = 0; term < kAugmented; ++term) {
                    core::at(core::at(rows, row), term) -= factor * core::at(core::at(rows, column), term);
                }
            }
        }
    }
    Matrix result{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            cell(result, row, column) = core::at(core::at(rows, row), kSide + column);
        }
    }
    return result;
}

std::array<double, kSide> transform(const std::array<double, kSide>& vector, const Matrix& matrix)
{
    std::array<double, kSide> out{};
    for (std::size_t column = 0; column < kSide; ++column) {
        for (std::size_t term = 0; term < kSide; ++term) {
            core::at(out, column) += core::at(vector, term) * cell(matrix, term, column);
        }
    }
    return out;
}

Vec3 point(const Vec3& place, const Matrix& matrix)
{
    const std::array<double, kSide> out =
        transform({core::at(place, 0), core::at(place, 1), core::at(place, 2), 1.0}, matrix);
    return {core::at(out, 0) / core::at(out, 3), core::at(out, 1) / core::at(out, 3), core::at(out, 2) / core::at(out, 3)};
}

Vec3 minus(const Vec3& from, const Vec3& taken)
{
    return {core::at(from, 0) - core::at(taken, 0), core::at(from, 1) - core::at(taken, 1),
            core::at(from, 2) - core::at(taken, 2)};
}
Vec3 plus(const Vec3& one, const Vec3& other)
{
    return {core::at(one, 0) + core::at(other, 0), core::at(one, 1) + core::at(other, 1),
            core::at(one, 2) + core::at(other, 2)};
}
Vec3 scaled(const Vec3& vector, double factor)
{
    return {core::at(vector, 0) * factor, core::at(vector, 1) * factor, core::at(vector, 2) * factor};
}
double dot(const Vec3& one, const Vec3& other)
{
    return (core::at(one, 0) * core::at(other, 0)) + (core::at(one, 1) * core::at(other, 1)) +
           (core::at(one, 2) * core::at(other, 2));
}
Vec3 cross(const Vec3& one, const Vec3& other)
{
    return {(core::at(one, 1) * core::at(other, 2)) - (core::at(one, 2) * core::at(other, 1)),
            (core::at(one, 2) * core::at(other, 0)) - (core::at(one, 0) * core::at(other, 2)),
            (core::at(one, 0) * core::at(other, 1)) - (core::at(one, 1) * core::at(other, 0))};
}
Vec3 normalised(const Vec3& vector) { return scaled(vector, 1.0 / std::sqrt(dot(vector, vector))); }

// Direct3D's left-handed look-at and perspective (the game's: render_pc's choose_camera).
Matrix look_at(const Vec3& eye, const Vec3& target)
{
    const Vec3 forward = normalised(minus(target, eye));
    const Vec3 right = normalised(cross({0.0, 1.0, 0.0}, forward));
    const Vec3 up = cross(forward, right);
    Matrix view = identity();
    for (std::size_t row = 0; row < 3; ++row) {
        cell(view, row, 0) = core::at(right, row);
        cell(view, row, 1) = core::at(up, row);
        cell(view, row, 2) = core::at(forward, row);
    }
    cell(view, 3, 0) = -dot(right, eye);
    cell(view, 3, 1) = -dot(up, eye);
    cell(view, 3, 2) = -dot(forward, eye);
    return view;
}

Matrix perspective()
{
    const double aspect = static_cast<double>(kWidth) / kHeight;
    Matrix projection{};
    cell(projection, 0, 0) = 1.0 / kHalfFovTan;
    cell(projection, 1, 1) = aspect / kHalfFovTan;
    cell(projection, 2, 2) = kFarZ / (kFarZ - kNearZ);
    cell(projection, 2, 3) = 1.0;
    cell(projection, 3, 2) = -kNearZ * kFarZ / (kFarZ - kNearZ);
    return projection;
}

// A turn about y (radians), then a move.
Matrix placement(const Vec3& move, double turn)
{
    Matrix matrix = identity();
    cell(matrix, 0, 0) = std::cos(turn);
    cell(matrix, 0, 2) = -std::sin(turn);
    cell(matrix, 2, 0) = std::sin(turn);
    cell(matrix, 2, 2) = std::cos(turn);
    cell(matrix, 3, 0) = core::at(move, 0);
    cell(matrix, 3, 1) = core::at(move, 1);
    cell(matrix, 3, 2) = core::at(move, 2);
    return matrix;
}

using Floats16 = std::array<float, kSide * kSide>;
Floats16 floats(const Matrix& matrix)
{
    Floats16 out{};
    for (std::size_t index = 0; index < out.size(); ++index) {
        core::at(out, index) = static_cast<float>(core::at(matrix, index));
    }
    return out;
}

using Rows = std::array<std::array<float, kSide>, kSide>;
Rows rows_of(const Matrix& matrix)
{
    Rows rows{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            core::at(core::at(rows, row), column) = static_cast<float>(cell(matrix, row, column));
        }
    }
    return rows;
}

Matrix from_rows(const Rows& rows)
{
    Matrix matrix{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            cell(matrix, row, column) = core::at(core::at(rows, row), column);
        }
    }
    return matrix;
}

// --- the scene ------------------------------------------------------------------------------------------------------

struct ColourVertex {
    std::array<float, 3> position{};
    uint32_t colour = 0;
};

// A quad: four corners (in its own space), a colour.
struct Quad {
    std::array<Vec3, 4> corners{};
    uint32_t colour = 0;
};

constexpr Quad kGround{.corners = {{{-200.0, 0.0, -200.0}, {200.0, 0.0, -200.0}, {200.0, 0.0, 200.0}, {-200.0, 0.0, 200.0}}},
                       .colour = 0xFF909090};
constexpr Quad kMover{.corners = {{{-20.0, 0.0, 0.0}, {20.0, 0.0, 0.0}, {20.0, 30.0, 0.0}, {-20.0, 30.0, 0.0}}},
                      .colour = 0xFFC04040};
constexpr Quad kSkinBefore{.corners = {{{30.0, 0.0, -20.0}, {60.0, 0.0, -20.0}, {60.0, 25.0, -20.0}, {30.0, 25.0, -20.0}}},
                           .colour = 0xFF40C040};
constexpr Vec3 kSkinCentre{45.0, 12.5, -20.0};
constexpr double kSkinGrowth = 1.15;
constexpr Vec3 kSkinMove{3.0, 2.0, 0.0};
constexpr Vec3 kOutOfView{0.0, -9000.0, 0.0};

// The skinned quad this frame: the frame before's grown by 15% about its centre and moved.
Quad skin_now()
{
    Quad quad = kSkinBefore;
    for (Vec3& corner : quad.corners) {
        corner = plus(plus(kSkinCentre, scaled(minus(corner, kSkinCentre), kSkinGrowth)), kSkinMove);
    }
    return quad;
}

// The frame's state: the camera, the mover's place and turn.
struct Pose {
    Vec3 eye{};
    Vec3 mover{};
    double turn = 0.0;
};
constexpr Pose kBefore{.eye = {0.0, 60.0, -160.0}, .mover = {-10.0, 0.0, 10.0}, .turn = 0.0};
constexpr Pose kNow{.eye = {8.0, 62.0, -150.0}, .mover = {5.0, 0.0, 12.0}, .turn = 0.2};
constexpr Vec3 kLookAt{0.0, 10.0, 0.0};

std::vector<ColourVertex> triangles(const Quad& quad, const Matrix& world)
{
    std::vector<ColourVertex> out;
    for (const std::size_t index : {0U, 1U, 2U, 0U, 2U, 3U}) {
        const Vec3 corner = point(core::at(quad.corners, index), world);
        out.push_back({.position = {static_cast<float>(core::at(corner, 0)), static_cast<float>(core::at(corner, 1)),
                                    static_cast<float>(core::at(corner, 2))},
                       .colour = quad.colour});
    }
    return out;
}

// The round trip's scene: a lattice of thin bars over the ground (the detail an upscaler must rebuild).
constexpr std::array<uint32_t, 3> kBarColours{0xFFFFFFFFU, 0xFF202020U, 0xFFE0C040U};
constexpr std::array<uint32_t, 2> kRailColours{0xFF3050D0U, 0xFFF0F0F0U};
std::vector<ColourVertex> bars()
{
    constexpr int kBars = 90;
    constexpr double kLeft = -90.0;
    constexpr double kSpacing = 2.0;
    constexpr double kBarWidth = 0.7;
    constexpr double kBarDepth = -30.0;
    constexpr double kBarHeight = 40.0;
    constexpr int kHeightSteps = 7;
    constexpr double kRailFirst = 1.0;
    constexpr double kRailSpacing = 0.6;
    constexpr double kRailHeight = 0.25;
    constexpr double kRailDepth = -31.0;
    std::vector<ColourVertex> out;
    for (int index = 0; index < kBars; ++index) {
        const double left = kLeft + (kSpacing * index);
        const double top = kBarHeight + (index % kHeightSteps);
        const Quad bar{.corners = {{{left, 0.0, kBarDepth},
                                    {left + kBarWidth, 0.0, kBarDepth},
                                    {left + kBarWidth, top, kBarDepth},
                                    {left, top, kBarDepth}}},
                       .colour = core::at(kBarColours, static_cast<std::size_t>(index) % kBarColours.size())};
        const std::vector<ColourVertex> made = triangles(bar, identity());
        out.insert(out.end(), made.begin(), made.end());
        // (and as many lying bars across them, a little in front: detail along y)
        const double bottom = kRailFirst + (kRailSpacing * index);
        const Quad rail{.corners = {{{kLeft, bottom, kRailDepth},
                                     {-kLeft, bottom, kRailDepth},
                                     {-kLeft, bottom + kRailHeight, kRailDepth},
                                     {kLeft, bottom + kRailHeight, kRailDepth}}},
                        .colour = core::at(kRailColours, static_cast<std::size_t>(index) % kRailColours.size())};
        const std::vector<ColourVertex> across = triangles(rail, identity());
        out.insert(out.end(), across.begin(), across.end());
    }
    return out;
}

struct Buffers {
    render::GpuVertexBuffer* skin = nullptr; // (one, rewritten for each body each frame - as the game's skinned meshes)
};

render::GpuVertexBuffer* make_dynamic_buffer(render::Gpu& gpu, std::size_t vertices)
{
    render::GpuVertexBuffer* buffer = nullptr;
    const auto bytes = static_cast<uint32_t>(vertices * sizeof(ColourVertex));
    if (gpu.create_vertex_buffer(bytes, value::kUsageWriteOnly | value::kUsageDynamic, kFvf, value::kPoolDefault, &buffer) !=
        value::kResultOk) {
        return nullptr;
    }
    return buffer;
}

// A body's vertices written over the buffer's (a discard: what was drawn from it keeps its memory).
void rewrite(render::Gpu& gpu, render::GpuVertexBuffer* buffer, const std::vector<ColourVertex>& vertices)
{
    void* data = nullptr;
    if (gpu.lock_vertex_buffer(buffer, 0, 0, &data, value::kLockDiscard) == value::kResultOk) {
        std::memcpy(data, vertices.data(), vertices.size() * sizeof(ColourVertex));
        gpu.unlock_vertex_buffer(buffer);
    }
}

void common_states(render::Gpu& gpu)
{
    using render::GpuRenderState;
    using render::GpuStageState;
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
}

// --- a frame as draw_viewport makes it ------------------------------------------------------------------------------

struct Targets {
    GpuSurface* colour = nullptr;
    GpuSurface* depth = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};

bool make_targets(render::Gpu& gpu, uint32_t width, uint32_t height, Targets* out)
{
    out->width = width;
    out->height = height;
    const render::GpuSurfaceDesc colour{.width = width,
                                        .height = height,
                                        .format = value::kFormatX8R8G8B8,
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

enum class SceneKind : uint8_t { kMotion, kBars };

// What a frame drew with: the rectangle, the jitter, the (jittered) projection.
struct Drawn {
    std::array<uint32_t, 4> rect{};
    std::array<float, 2> jitter{};
    Matrix view{};
    Matrix projection{}; // jittered
};

// (round RR1) What the passes inside a view are told about Ray Reconstruction (vulkan_upscale.h
// ray_reconstruction_active), read where ReSTIR GI and the denoiser ask: at opaque_drawn.
struct ViewProbe {
    int views = 0;
    bool reconstructs = false; // (the last view's answer)
};
ViewProbe& view_probe()
{
    static ViewProbe probe;
    return probe;
}
class ProbeListener final : public render::rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return render::rt::ViewOrder::kDenoise; }
    void opaque_drawn(const render::rt::ViewDrawn& /*view*/) override
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        ++view_probe().views;
        view_probe().reconstructs = render::vulkan::ray_reconstruction_active();
    }
};
// (a split view's stand-in: the next frames drawn whole and unjittered whatever scale is asked - as render_pc draws a
// view that isn't the frame's one viewport)
bool& draw_whole()
{
    static bool whole = false;
    return whole;
}

Drawn draw_frame(render::Gpu& gpu, const Targets& targets, SceneKind kind, const Pose& pose, const Buffers& buffers,
                 bool skin_moved)
{
    gpu.begin_scene();
    gpu.set_render_target(0, targets.colour);
    gpu.set_depth_surface(targets.depth);
    gpu.set_viewport({.x = 0, .y = 0, .width = targets.width, .height = targets.height, .min_z = 0.0F, .max_z = 1.0F});
    gpu.clear(0, nullptr, value::kClearTarget | value::kClearDepth | value::kClearStencil, kSkyColour, 1.0F, 0);
    const std::array<uint32_t, 4> output{0, 0, targets.width, targets.height};
    render::rt::ViewScale scale = render::rt::view_scale();
    if (draw_whole()) {
        scale = {};
    }
    Drawn drawn;
    drawn.rect = scale.on ? render::rt::scaled_rect(output, scale.scale) : output;
    drawn.jitter = scale.on ? scale.jitter : std::array<float, 2>{};
    drawn.view = look_at(pose.eye, kLookAt);
    Rows projection = rows_of(perspective());
    if (scale.on) {
        render::rt::jitter_projection(&projection, drawn.jitter, core::at(drawn.rect, 2), core::at(drawn.rect, 3));
    }
    drawn.projection = from_rows(projection);
    gpu.set_viewport({.x = 0,
                      .y = 0,
                      .width = core::at(drawn.rect, 2),
                      .height = core::at(drawn.rect, 3),
                      .min_z = 0.0F,
                      .max_z = 1.0F});
    const Floats16 view_floats = floats(drawn.view);
    const Floats16 projection_floats = floats(drawn.projection);
    const Floats16 identity_floats = floats(identity());
    gpu.set_transform(render::GpuTransform::kWorld, identity_floats.data());
    gpu.set_transform(render::GpuTransform::kView, view_floats.data());
    gpu.set_transform(render::GpuTransform::kProjection, projection_floats.data());
    render::rt::ViewDrawn view;
    view.camera.view = rows_of(drawn.view);
    view.camera.projection = projection;
    view.rect = drawn.rect;
    view.output_rect = output;
    view.jitter = drawn.jitter;
    view.scaled = scale.on; // (as render_pc: the frame's one viewport, drawn as the scale asked)
    view.depth_range = {0.0F, 1.0F};
    render::rt::view_begins(view);
    common_states(gpu);
    // the ground (the level's: key 0)
    gpu.set_motion_source({});
    std::vector<ColourVertex> ground = triangles(kGround, identity());
    gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 2, ground.data(), sizeof(ColourVertex));
    if (kind == SceneKind::kMotion) {
        // the mover (its key's world transform)
        const Floats16 mover = floats(placement(pose.mover, pose.turn));
        gpu.set_transform(render::GpuTransform::kWorld, mover.data());
        gpu.set_motion_source({.key = kMoverKey});
        std::vector<ColourVertex> quad = triangles(kMover, identity());
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 2, quad.data(), sizeof(ColourVertex));
        gpu.set_transform(render::GpuTransform::kWorld, identity_floats.data());
        // the skinned quad, and another body of the same mesh after it (out of the view): one buffer, each written over
        // the last as it is drawn
        gpu.set_stream_source(0, buffers.skin, 0, sizeof(ColourVertex));
        gpu.set_motion_source({.key = kSkinKey});
        rewrite(gpu, buffers.skin, triangles(skin_moved ? skin_now() : kSkinBefore, identity()));
        gpu.draw(render::GpuPrimitive::kTriangleList, 0, 2);
        gpu.set_motion_source({.key = kOtherSkinKey});
        rewrite(gpu, buffers.skin, triangles(kSkinBefore, placement(kOutOfView, 0.0)));
        gpu.draw(render::GpuPrimitive::kTriangleList, 0, 2);
        gpu.set_motion_source({});
    } else {
        std::vector<ColourVertex> detail = bars();
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, static_cast<uint32_t>(detail.size() / 3), detail.data(),
                             sizeof(ColourVertex));
    }
    render::rt::opaque_view_drawn(view);
    render::rt::world_view_drawn(view);
    gpu.end_scene();
    gpu.present();
    return drawn;
}

// --- read-backs ----------------------------------------------------------------------------------------------------

bool read_floats(render::vulkan::Image* image, uint32_t channels, std::vector<float>* out)
{
    render::vulkan::Backend& state = render::vulkan::backend();
    const std::scoped_lock lock(state.mutex);
    if (!render::vulkan::finish_work(state)) {
        return false;
    }
    const std::size_t pixels = static_cast<std::size_t>(image->extent.width) * image->extent.height;
    const bool half = image->format == VK_FORMAT_R16G16B16A16_SFLOAT;
    const std::size_t bytes = half ? sizeof(uint16_t) : sizeof(float);
    std::vector<uint8_t> raw(pixels * channels * bytes);
    if (!state.memory.read_image_level(image, 0, &raw)) {
        return false;
    }
    out->resize(pixels * channels);
    for (std::size_t index = 0; index < out->size(); ++index) {
        if (half) {
            const auto bits = static_cast<uint16_t>(core::at(raw, index * bytes) |
                                                    (core::at(raw, (index * bytes) + 1) << kBitsPerByte));
            core::at(*out, index) = render::vulkan::half_to_float(bits);
        } else {
            float number = 0.0F;
            std::memcpy(&number, std::span(raw).subspan(index * bytes, bytes).data(), bytes);
            core::at(*out, index) = number;
        }
    }
    return true;
}

bool read_colour(const Targets& targets, std::vector<uint8_t>* texels)
{
    return render::vulkan::read_surface(targets.colour, texels) &&
           texels->size() == static_cast<std::size_t>(targets.width) * targets.height * kPixelBytes;
}

// --- the processor's motion ----------------------------------------------------------------------------------------

struct Hit {
    int object = -1; // -1 the sky, 0 ground, 1 mover, 2 skin
    Vec3 previous{}; // where the point was the frame before (world)
};

// A ray (from its start along its direction) against a quad (world corners): the distance, and the point's place in
// the quad (two triangles' barycentrics) - Moller and Trumbore's test.
struct Ray {
    Vec3 start{};
    Vec3 along{};
};
bool intersect(const Ray& ray, const std::array<Vec3, 4>& corners, double* distance, std::array<double, 4>* weights)
{
    constexpr double kParallel = 1e-12;
    bool found = false;
    for (const std::array<std::size_t, 3> triangle :
         {std::array<std::size_t, 3>{0, 1, 2}, std::array<std::size_t, 3>{0, 2, 3}}) {
        const Vec3& first = core::at(corners, core::at(triangle, 0));
        const Vec3 edge1 = minus(core::at(corners, core::at(triangle, 1)), first);
        const Vec3 edge2 = minus(core::at(corners, core::at(triangle, 2)), first);
        const Vec3 normal_part = cross(ray.along, edge2);
        const double determinant = dot(edge1, normal_part);
        if (std::fabs(determinant) < kParallel) {
            continue;
        }
        const Vec3 offset = minus(ray.start, first);
        const double along1 = dot(offset, normal_part) / determinant;
        const Vec3 turned = cross(offset, edge1);
        const double along2 = dot(ray.along, turned) / determinant;
        const double travelled = dot(edge2, turned) / determinant;
        if (along1 < 0.0 || along2 < 0.0 || along1 + along2 > 1.0 || travelled <= 0.0 ||
            (found && travelled >= *distance)) {
            continue;
        }
        found = true;
        *distance = travelled;
        *weights = {};
        core::at(*weights, core::at(triangle, 0)) = 1.0 - along1 - along2;
        core::at(*weights, core::at(triangle, 1)) = along1;
        core::at(*weights, core::at(triangle, 2)) = along2;
    }
    return found;
}

Vec3 blend(const std::array<Vec3, 4>& corners, const std::array<double, 4>& weights)
{
    Vec3 out{};
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        out = plus(out, scaled(core::at(corners, corner), core::at(weights, corner)));
    }
    return out;
}

std::array<Vec3, 4> world_corners(const Quad& quad, const Matrix& world)
{
    std::array<Vec3, 4> out{};
    for (std::size_t corner = 0; corner < out.size(); ++corner) {
        core::at(out, corner) = point(core::at(quad.corners, corner), world);
    }
    return out;
}

// What the ray through a point of the drawn rectangle (pixels: Direct3D 9's centres are whole numbers) of `drawn`
// hits, and where that was the frame before.
struct Spot {
    double x = 0.0;
    double y = 0.0;
};
Hit trace(const Drawn& drawn, Spot spot)
{
    const auto width = static_cast<double>(core::at(drawn.rect, 2));
    const auto height = static_cast<double>(core::at(drawn.rect, 3));
    const Matrix to_world = inverse(multiply(drawn.view, drawn.projection));
    const double across = (spot.x / width * 2.0) - 1.0;
    const double up = 1.0 - (spot.y / height * 2.0);
    const Vec3 nearest = point({across, up, 0.0}, to_world);
    const Vec3 farthest = point({across, up, 1.0}, to_world);
    const Ray ray{.start = nearest, .along = minus(farthest, nearest)};
    Hit hit;
    double best = std::numeric_limits<double>::infinity();
    std::array<double, 4> weights{};
    double distance = best;
    if (intersect(ray, world_corners(kGround, identity()), &distance, &weights) && distance < best) {
        best = distance;
        hit = {.object = 0, .previous = blend(world_corners(kGround, identity()), weights)};
    }
    distance = best;
    if (intersect(ray, world_corners(kMover, placement(kNow.mover, kNow.turn)), &distance, &weights) && distance < best) {
        best = distance;
        hit = {.object = 1, .previous = blend(world_corners(kMover, placement(kBefore.mover, kBefore.turn)), weights)};
    }
    distance = best;
    if (intersect(ray, skin_now().corners, &distance, &weights) && distance < best) {
        hit = {.object = 2, .previous = blend(kSkinBefore.corners, weights)};
    }
    if (hit.object < 0) {
        hit.previous = farthest; // (the sky: the depth's far plane, as the preparation pass reads it)
    }
    return hit;
}

// --- the checks ----------------------------------------------------------------------------------------------------

void check_jitter(Tally* tally)
{
    using render::vulkan::upscale_jitter;
    using render::vulkan::upscale_jitter_phases;
    // (Halton 2: 1/2, 1/4, 3/4...; Halton 3: 1/3, 2/3, 1/9...; each less a half)
    constexpr uint32_t kCycle = 8;
    constexpr float kHalf = 0.5F;
    constexpr float kExact = 1e-6F;
    const std::array<std::array<float, 2>, 2> expected{{{0.5F - kHalf, (1.0F / 3.0F) - kHalf},
                                                       {0.25F - kHalf, (2.0F / 3.0F) - kHalf}}};
    bool halton = true;
    for (uint32_t index = 0; index < expected.size(); ++index) {
        const std::array<float, 2> offset = upscale_jitter(index, kCycle);
        for (std::size_t axis = 0; axis < offset.size(); ++axis) {
            halton = halton && std::fabs(core::at(offset, axis) - core::at(core::at(expected, index), axis)) < kExact;
        }
    }
    tally->check(halton, "the jitter is Halton (2, 3) from its first point, centred on the pixel");
    // (ratio: phases)
    constexpr std::array<std::pair<float, uint32_t>, 4> kPhases{
        {{1.0F, kCycle}, {1.5F, 18}, {2.0F, 32}, {3.0F, 72}}};
    bool cycles = true;
    for (const auto& [ratio, count] : kPhases) {
        cycles = cycles && upscale_jitter_phases(ratio) == count;
    }
    tally->check(cycles, "the cycle: ceil(8 x ratio^2), at least 8 (8, 18, 32, 72)");
    constexpr float kPerformance = 2.0F;
    constexpr double kCentred = 0.02;
    const uint32_t phases = upscale_jitter_phases(kPerformance);
    double sum_x = 0.0;
    double sum_y = 0.0;
    bool inside = true;
    for (uint32_t index = 0; index < phases; ++index) {
        const std::array<float, 2> offset = upscale_jitter(index, phases);
        inside = inside && std::fabs(core::at(offset, 0)) <= kHalf && std::fabs(core::at(offset, 1)) <= kHalf;
        sum_x += core::at(offset, 0);
        sum_y += core::at(offset, 1);
    }
    tally->check(inside && std::fabs(sum_x / phases) < kCentred && std::fabs(sum_y / phases) < kCentred,
                 text::format("a cycle's offsets inside the pixel, their mean at its centre (%.4f, %.4f)", sum_x / phases,
                              sum_y / phases));
    tally->check(upscale_jitter(phases, phases) == upscale_jitter(0, phases), "the cycle repeats");
}

void check_motion(render::Gpu& gpu, const Targets& targets, const Buffers& buffers, Tally* tally)
{
    // two frames: the one before (its own frame before: itself), then the moved one
    draw_frame(gpu, targets, SceneKind::kMotion, kBefore, buffers, false);
    draw_frame(gpu, targets, SceneKind::kMotion, kBefore, buffers, false);
    const Drawn drawn = draw_frame(gpu, targets, SceneKind::kMotion, kNow, buffers, true);
    const render::vulkan::UpscaleImages images = render::vulkan::upscale_images();
    std::vector<float> motion;
    tally->check(images.motion != nullptr && read_floats(images.motion, 4, &motion), "the motion read back");
    if (motion.empty()) {
        return;
    }
    const uint32_t stride = images.motion->extent.width;
    const auto width = static_cast<double>(core::at(drawn.rect, 2));
    const auto height = static_cast<double>(core::at(drawn.rect, 3));
    const Matrix before_clip = multiply(look_at(kBefore.eye, kLookAt), perspective());
    constexpr double kClearCut = 1.5;     // (pixels: the same object this far off each way)
    constexpr double kShareOfMove = 0.01; // (the error allowed: 1% of a longer move)
    constexpr std::size_t kChannels = 4;
    std::array<int, 4> counted{};
    std::array<double, 4> worst{};
    std::array<int, 4> moved{};
    for (uint32_t row = 0; row < core::at(drawn.rect, 3); ++row) {
        for (uint32_t column = 0; column < core::at(drawn.rect, 2); ++column) {
            // (Direct3D 9's pixel centres: the Vulkan Gpu moves the draws half a pixel onto Vulkan's)
            const Spot spot{.x = static_cast<double>(column), .y = static_cast<double>(row)};
            const Hit hit = trace(drawn, spot);
            bool clear = true;
            for (const std::array<double, 2> step :
                 {std::array<double, 2>{1.0, 0.0}, std::array<double, 2>{-1.0, 0.0}, std::array<double, 2>{0.0, 1.0},
                  std::array<double, 2>{0.0, -1.0}}) {
                const Spot near_by{.x = spot.x + (kClearCut * core::at(step, 0)), .y = spot.y + (kClearCut * core::at(step, 1))};
                clear = clear && trace(drawn, near_by).object == hit.object;
            }
            if (!clear) {
                continue;
            }
            const std::array<double, kSide> clip = transform(
                {core::at(hit.previous, 0), core::at(hit.previous, 1), core::at(hit.previous, 2), 1.0}, before_clip);
            const double before_u = ((core::at(clip, 0) / core::at(clip, 3)) * 0.5) + 0.5;
            const double before_v = 0.5 - ((core::at(clip, 1) / core::at(clip, 3)) * 0.5);
            const double now_u = (spot.x - core::at(drawn.jitter, 0)) / width;
            const double now_v = (spot.y - core::at(drawn.jitter, 1)) / height;
            const double expect_x = (before_u - now_u) * width;
            const double expect_y = (before_v - now_v) * height;
            const std::size_t at = ((static_cast<std::size_t>(row) * stride) + column) * kChannels;
            const double got_x = static_cast<double>(core::at(motion, at)) * width;
            const double got_y = static_cast<double>(core::at(motion, at + 1)) * height;
            const auto slot = static_cast<std::size_t>(hit.object) + 1; // (the sky's -1 first)
            const double error = std::hypot(got_x - expect_x, got_y - expect_y);
            const double length = std::hypot(expect_x, expect_y);
            ++core::at(counted, slot);
            core::at(worst, slot) =
                std::max(core::at(worst, slot), error / std::max(1.0, length * kShareOfMove / kMotionTolerancePixels));
            if (length > 1.0) {
                ++core::at(moved, slot);
            }
        }
    }
    const std::array<const char*, 4> names{"the sky (from the depth)", "the ground (key 0: the camera's motion)",
                                           "the moving quad (its key's world transform)",
                                           "the skinned quad (the frame before's vertices)"};
    constexpr int kLeastPixels = 200;
    for (std::size_t object = 0; object < names.size(); ++object) {
        tally->check(core::at(counted, object) > kLeastPixels && core::at(moved, object) > core::at(counted, object) / 2 &&
                         core::at(worst, object) <= kMotionTolerancePixels,
                     text::format("motion of %s: %d clear-cut pixels (%d moving more than a pixel), worst error %.4f px "
                                  "(1%% of the move allowed above 2 px)",
                                  core::at(names, object), core::at(counted, object), core::at(moved, object),
                                  core::at(worst, object)));
    }
}

// The peak signal-to-noise ratio of a picture against a reference (dB; 99 when they are the same).
double psnr(const std::vector<uint8_t>& picture, const std::vector<uint8_t>& reference)
{
    constexpr std::size_t kAlphaByte = 3;
    constexpr double kSame = 99.0;
    constexpr double kDecibels = 10.0;
    constexpr double kPeak = 255.0;
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t index = 0; index < picture.size() && index < reference.size(); ++index) {
        if ((index % kPixelBytes) == kAlphaByte) {
            continue;
        }
        const double difference = static_cast<double>(core::at(picture, index)) - core::at(reference, index);
        sum += difference * difference;
        ++count;
    }
    const double mean_square = sum / static_cast<double>(std::max<std::size_t>(count, 1));
    return mean_square <= 0.0 ? kSame : kDecibels * std::log10(kPeak * kPeak / mean_square);
}

void save_ppm(const Options& options, const char* name, const std::vector<uint8_t>& bgrx, uint32_t width, uint32_t height)
{
    if (options.save.empty()) {
        return;
    }
    std::ofstream file(options.save + "/" + name, std::ios::binary);
    if (!file) {
        return;
    }
    file << "P6\n" << width << ' ' << height << "\n255\n";
    for (std::size_t at = 0; at + kPixelBytes <= bgrx.size(); at += kPixelBytes) {
        const std::array<char, 3> rgb{static_cast<char>(core::at(bgrx, at + 2)), static_cast<char>(core::at(bgrx, at + 1)),
                                      static_cast<char>(core::at(bgrx, at))};
        file.write(rgb.data(), static_cast<std::streamsize>(rgb.size()));
    }
}

// The still scene upscaled for kStillFrames frames: the last frame's whole target.
bool upscaled_still(render::Gpu& gpu, const Targets& targets, const Buffers& buffers, std::vector<uint8_t>* out)
{
    for (int frame = 0; frame < kStillFrames; ++frame) {
        draw_frame(gpu, targets, SceneKind::kBars, kBefore, buffers, false);
    }
    return read_colour(targets, out);
}

void check_round_trip(render::Gpu& gpu, const Options& options, const Targets& targets, const Buffers& buffers,
                      render::vulkan::UpscaleSettings settings, Tally* tally)
{
    // the reference: the scene at 4 x 4 the size, averaged down (no upscaler)
    render::vulkan::set_upscale_settings({});
    std::vector<uint8_t> reference(static_cast<std::size_t>(kWidth) * kHeight * kPixelBytes);
    std::vector<uint8_t> native;
    {
        Targets large;
        const bool made = make_targets(gpu, kWidth * kSuper, kHeight * kSuper, &large);
        std::vector<uint8_t> texels;
        const bool drawn =
            made && (draw_frame(gpu, large, SceneKind::kBars, kBefore, buffers, false), read_colour(large, &texels));
        tally->check(drawn, "the 4 x 4 supersampled reference drawn");
        if (drawn) {
            constexpr std::size_t kColourBytes = 3;
            constexpr std::size_t kBigWidth = static_cast<std::size_t>(kWidth) * kSuper;
            for (std::size_t row = 0; row < kHeight; ++row) {
                for (std::size_t column = 0; column < kWidth; ++column) {
                    for (std::size_t channel = 0; channel < kColourBytes; ++channel) {
                        uint32_t sum = 0;
                        for (std::size_t sub_row = 0; sub_row < kSuper; ++sub_row) {
                            for (std::size_t sub_column = 0; sub_column < kSuper; ++sub_column) {
                                const std::size_t big =
                                    ((((row * kSuper) + sub_row) * kBigWidth) + (column * kSuper) + sub_column);
                                sum += core::at(texels, (big * kPixelBytes) + channel);
                            }
                        }
                        core::at(reference, (((row * kWidth) + column) * kPixelBytes) + channel) =
                            static_cast<uint8_t>((sum + (kSuper * kSuper / 2)) / (kSuper * kSuper));
                    }
                }
            }
        }
        release_targets(gpu, large);
        draw_frame(gpu, targets, SceneKind::kBars, kBefore, buffers, false);
        read_colour(targets, &native);
    }
    save_ppm(options, "reference.ppm", reference, kWidth, kHeight);
    save_ppm(options, "native.ppm", native, kWidth, kHeight);
    const double native_psnr = psnr(native, reference);
    // upscaled
    render::vulkan::set_upscale_settings(settings);
    std::vector<uint8_t> upscaled;
    const bool ran = upscaled_still(gpu, targets, buffers, &upscaled);
    const char* name = render::vulkan::upscale_provider_name();
    const std::string provider = name != nullptr ? name : "none";
    tally->check(ran && render::vulkan::upscale_passes() > 0, text::format("%s ran %d frames", provider.c_str(), kStillFrames));
    save_ppm(options, (provider + "_upscaled.ppm").c_str(), upscaled, kWidth, kHeight);
    const double upscaled_psnr = psnr(upscaled, reference);
    const render::rt::ViewScale scale = render::rt::view_scale();
    tally->check(scale.on, text::format("the view drawn at %.0f%% of the output", static_cast<double>(scale.scale) * 100.0));
    // the output: no NaN, the whole output covered (the reactive and output images read too)
    std::vector<float> output;
    const render::vulkan::UpscaleImages images = render::vulkan::upscale_images();
    bool finite = images.output != nullptr && read_floats(images.output, 4, &output);
    for (const float number : output) {
        finite = finite && std::isfinite(number);
    }
    tally->check(finite && images.output->extent.width == kWidth && images.output->extent.height == kHeight,
                 text::format("%s's output %ux%u, no NaN or infinity", provider.c_str(), kWidth, kHeight));
    // (a lattice of thin bars: aliased at any size - the upscaler, from fewer pixels, at least near the full size's own)
    tally->check(upscaled_psnr > native_psnr - 1.0,
                 text::format("%s at %.0f%%: PSNR %.2f dB against the 4x4 reference (the full size without AA %.2f dB)",
                              provider.c_str(), static_cast<double>(scale.scale) * 100.0, upscaled_psnr, native_psnr));
    if (provider == "FSR") {
        // the same again from a reset: the same bytes
        render::vulkan::set_upscale_settings({});
        render::vulkan::set_upscale_settings(settings);
        std::vector<uint8_t> again;
        upscaled_still(gpu, targets, buffers, &again);
        // (at the output's own size - native AA - FSR's passes on the AMD GPU here aren't bit-exact run to run: noted)
        const bool same = again == upscaled;
        if (scale.scale < 1.0F || same) {
            tally->check(same, "FSR: two runs of the same frames give the same bytes");
        } else {
            text::print("  note FSR at 100%%: two runs differ (PSNR between them %.2f dB)\n", psnr(again, upscaled));
        }
    }
    // the offset made the other ways (the jitter's sign the other way, no pixel-centre alignment, the alignment the
    // other way): each worse
    const render::vulkan::UpscaleJitterTerms chosen = render::vulkan::upscale_jitter_terms();
    const auto negated = [](std::array<float, 2> values, std::size_t axis) {
        core::at(values, axis) = -core::at(values, axis);
        return values;
    };
    struct Alternative {
        const char* name = nullptr;
        render::vulkan::UpscaleJitterTerms terms;
        bool alignment = false;
        double slack = 0.0; // (dB the alternative may come within: one axis' sign matters little where the picture's
                            // detail lies mostly along the other)
    };
    const std::array<Alternative, 5> alternatives{{
        {.name = "the jitter reversed",
         .terms = {.sign = negated(negated(chosen.sign, 0), 1), .align = chosen.align}},
        {.name = "the jitter's x reversed",
         .terms = {.sign = negated(chosen.sign, 0), .align = chosen.align},
         .slack = kAxisSlack},
        {.name = "the jitter's y reversed",
         .terms = {.sign = negated(chosen.sign, 1), .align = chosen.align},
         .slack = kAxisSlack},
        {.name = "no pixel-centre alignment", .terms = {.sign = chosen.sign, .align = {0.0F, 0.0F}}, .alignment = true},
        {.name = "the alignment reversed",
         .terms = {.sign = chosen.sign, .align = {-core::at(chosen.align, 0), -core::at(chosen.align, 1)}},
         .alignment = true},
    }};
    if (options.grid) {
        // every combination's PSNR (finding a library's convention)
        for (const float sign_x : {1.0F, -1.0F}) {
            for (const float sign_y : {1.0F, -1.0F}) {
                for (const float align : {-1.0F, 0.0F, 1.0F}) {
                    const render::vulkan::UpscaleJitterTerms terms{.sign = {sign_x, sign_y}, .align = {align, align}};
                    render::vulkan::set_upscale_jitter_terms(&terms);
                    render::vulkan::set_upscale_settings({});
                    render::vulkan::set_upscale_settings(settings);
                    std::vector<uint8_t> tried;
                    upscaled_still(gpu, targets, buffers, &tried);
                    text::print("  grid: sign %+.0f %+.0f align %+.0f: %.2f dB\n", static_cast<double>(sign_x),
                                static_cast<double>(sign_y), static_cast<double>(align), psnr(tried, reference));
                }
            }
        }
    }
    for (const Alternative& alternative : alternatives) {
        if (alternative.alignment && scale.scale >= 1.0F) {
            continue; // (drawn at the output's size: no alignment to make)
        }
        render::vulkan::set_upscale_jitter_terms(&alternative.terms);
        render::vulkan::set_upscale_settings({});
        render::vulkan::set_upscale_settings(settings);
        std::vector<uint8_t> tried;
        upscaled_still(gpu, targets, buffers, &tried);
        const double other_psnr = psnr(tried, reference);
        tally->check(upscaled_psnr > other_psnr - alternative.slack,
                     text::format("%s: the offset as given beats %s (%.2f against %.2f dB)", provider.c_str(),
                                  alternative.name, upscaled_psnr, other_psnr));
    }
    render::vulkan::set_upscale_jitter_terms(nullptr);
    render::vulkan::set_upscale_settings({});
}

// --- (round RX) Ray Reconstruction against its input's level ---------------------------------------------------------

constexpr uint32_t kRrChecker = 8;          // (the floor's albedo checker, pixels)
constexpr float kRrAlbedoDark = 0.25F;
constexpr float kRrAlbedoLight = 0.65F;
constexpr int kRrFrames = 64;
constexpr float kRrCameraGrey = 0.18F;      // (the camera's middle grey: where a lit floor sits at its exposure)
constexpr float kRrNightPreExposure = 68000.0F; // (BO's night street: the camera's +16 stops)
constexpr float kRrHalfMost = 65504.0F;     // (rt_daylight.h kFrameHalfMost: what a write past fp16 holds)
constexpr uint32_t kRrPatch = 24;           // (the emitter's square, pixels of the drawn size)
constexpr float kRrToneWhite = 16.0F;       // (ACES's white, about 6.5 stops over middle grey - vulkan_hdr.h)
constexpr double kRrKeepTolerance = 0.03;
constexpr double kRrDriftTolerance = 0.02; // (round AE: a slowly adapting camera's cost to Ray Reconstruction)
constexpr double kRrHaloTolerance = 0.05; // (beside an emitter 10^5 x the floor Ray Reconstruction leaves a faint dark halo: -3.4 %)

struct RrImages {
    render::vulkan::Image colour, depth, motion, reactive, output, albedo, specular, normals, layer;
};

bool rr_image(render::vulkan::Backend& state, render::vulkan::Image* image, VkFormat format, render::vulkan::Extent extent)
{
    const render::vulkan::ImageRequest request{.format = format,
                                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                                               .extent = extent,
                                               .levels = 1,
                                               .samples = VK_SAMPLE_COUNT_1_BIT,
                                               .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                               .alpha_one = false};
    if (!state.memory.create_image(request, image)) {
        return false;
    }
    image->resting = VK_IMAGE_LAYOUT_GENERAL;
    return true;
}

// `values` (RGBA per pixel, the image's size) into an RGBA16F or R32F image; left in GENERAL.
bool rr_fill(render::vulkan::Backend& state, render::vulkan::Image* image, const std::vector<float>& values)
{
    const bool half = image->format == VK_FORMAT_R16G16B16A16_SFLOAT;
    std::vector<uint8_t> bytes(values.size() * (half ? sizeof(uint16_t) : sizeof(float)));
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (half) {
            const uint16_t bits = render::rt::to_half(core::at(values, index));
            core::at(bytes, index * 2) = static_cast<uint8_t>(bits & 0xFFU);
            core::at(bytes, (index * 2) + 1) = static_cast<uint8_t>(bits >> kBitsPerByte);
        } else {
            std::memcpy(std::span(bytes).subspan(index * sizeof(float), sizeof(float)).data(), &core::at(values, index),
                        sizeof(float));
        }
    }
    render::vulkan::DeviceBuffer staging;
    if (!state.memory.create_buffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, render::vulkan::BufferPlace::kUpload,
                                    &staging)) {
        return false;
    }
    std::memcpy(staging.mapped, bytes.data(), bytes.size());
    state.memory.flush(staging, 0, bytes.size());
    const bool done = state.memory.submit_now([&](VkCommandBuffer commands) {
        render::vulkan::Memory::record_upload_level(commands, image, 0, {.buffer = staging.buffer, .offset = 0});
        render::vulkan::Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL);
    });
    state.memory.destroy_buffer(&staging);
    return done;
}

struct RrResult {
    bool ran = false;
    bool finite = false;
    double floor_in = 0.0;  // the floor's mean luma in (away from the patch)
    double floor_out = 0.0; // and out
    double patch_out = 0.0; // the patch's centre out (0 without one)
    // (round AE) the whole frame's mean luma in and out, and the emitters' surroundings' (within 3 emitter sizes of one -
    // the emitters and the light they spread)
    double frame_in = 0.0;
    double frame_out = 0.0;
    double near_in = 0.0;
    double near_out = 0.0;
    // (round DD) the transparency layer's square out: at its place (its centre scaled to the output) and where it would
    // be shown if the layer's image were laid over the output whole (its drawn coordinates read as the output's)
    double layer_at = 0.0;
    double layer_ghost = 0.0;
    // (round RRLAYER) the net's output pixels over the last kRrNetFrames frames: each pixel's temporal standard deviation
    // of luma (mean, 99th percentile), 16 x 16 blocks' means' (99th percentile), the time-mean picture's sharpness (mean
    // |Laplacian|) and mean, against the net's true picture at the output's size (its coverage over each output pixel)
    double net_std = 0.0;
    double net_std_top = 0.0;
    double net_block_top = 0.0;
    double net_sharp = 0.0;
    double net_mean = 0.0;
    double net_true_sharp = 0.0;
    double net_true_mean = 0.0;
};

// (round RRLAYER) How a see-through net over the floor reaches Ray Reconstruction: not at all; in its transparency layer
// as the frame drew it (premultiplied, its alpha the coverage - the floor's light alone in the colour); in the colour
// (the floor x (1 - a) + the net x a) with the guides' albedo blended the same way, or with the floor's; in the
// transparency layer resolved over the jitter's phases (the coverage every phase gives, averaged - a still layer)
enum class RrNet : uint8_t { kNone, kLayer, kColourBlended, kColourFloor, kLayerResolved, kColourReactive };

// What Ray Reconstruction is given: a still floor - a checker of albedos lit by `level` x the albedo (its guide the
// albedo, its normal facing the camera, roughness 1) -, optionally emitters (`emitter`: their value, squares `patch`
// pixels wide - one in the middle, or `spots` of them scattered), and 1-sample noise (`noisy`: each pixel's light x an
// exponential draw of mean 1, new every frame - a path tracer's one sample).
struct RrScene {
    float level = kRrCameraGrey;
    float emitter = 0.0F;
    uint32_t patch = kRrPatch;
    uint32_t spots = 0;
    bool noisy = false;
    float pre_exposure = kRrNightPreExposure;
    // (a pre-exposure change: from frame `step_at` on, the light and the pre-exposure x `step` - the output read one
    // frame after it: whether the history is taken into the new pre-exposure)
    int step_at = 0;
    float step = 1.0F;
    // (the camera adapting: every frame the light and the pre-exposure x `drift`)
    float drift = 1.0F;
    // (round DD) a square of `layer_light` (alpha 1, premultiplied) in the transparency layer, `patch` drawn pixels wide,
    // centred at kRrLayerAt of the drawn size; `layer_whole`: the layer an image of the output's size with the view in
    // its top-left (as the colour target is - the game gave that before round DD) instead of exactly the drawn size
    float layer_light = 0.0F;
    bool layer_whole = false;
    // (round NOBIAS2) where the emitters' light is given: 0 in the colour, 1 in the transparency layer (alpha 0: added
    // over the surface, not denoised), 2 in the colour with the bias-current-colour hint at 0.9 on them; (round SUBPIX)
    // 3 splatted - the emitter's flux (its value x its area) in the layer, a Gaussian of half a pixel round its centre
    // where the frame's jitter puts it, normalised over the 3 x 3 pixels round it (the splat pass's), every frame; the
    // floor's light under it in the colour
    uint32_t route = 0;
    // (round NOBIAS2) an emitter smaller than a pixel under the jitter: lit one frame in `sparse` at `sparse` x its value
    // (the same light on average); the output then the mean of the last `sparse` frames
    uint32_t sparse = 1;
    // (round RRLAYER) a see-through net over the floor (strands kRrNetPitch drawn pixels apart, kRrNetStrand wide, alpha
    // kRrNetAlpha, albedo kRrNetAlbedo lit as the floor is), its coverage of each drawn pixel taken over the pixel's
    // footprint where the frame's jitter puts it (a mipmapped texture's), given as RrNet says
    RrNet net = RrNet::kNone;
    bool net_scene = false; // (the net's measurement: its frames read, the floor drawn at the jitter - also without a net)
};
constexpr std::array<double, 2> kRrLayerAt{0.6, 0.3};
constexpr double kRrNetPitch = 2.6;
constexpr double kRrNetStrand = 0.8;
constexpr float kRrNetAlpha = 0.85F;
constexpr float kRrNetAlbedo = 0.5F;
constexpr std::array<double, 4> kRrNetRect{0.15, 0.45, 0.5, 0.9}; // (x0, y0, x1, y1 of the drawn size)
constexpr int kRrNetFrames = 32;

// kRrFrames frames of Ray Reconstruction on `scene`: the floor's mean luma in and out (pixels more than 3 emitter sizes
// from every emitter), the middle emitter's centre out.
RrResult rr_floor(render::vulkan::Backend& state, const RrScene& scene)
{
    RrResult result;
    const render::vulkan::Extent output{.width = kWidth, .height = kHeight};
    const float ratio = render::vulkan::upscale_ratio(render::vulkan::UpscaleQuality::kQuality);
    const render::vulkan::Extent render_size{.width = static_cast<uint32_t>(std::lround(static_cast<float>(kWidth) * ratio)),
                                             .height = static_cast<uint32_t>(std::lround(static_cast<float>(kHeight) * ratio))};
    RrImages images;
    const std::array<std::pair<render::vulkan::Image*, VkFormat>, 9> made{{
        {&images.colour, VK_FORMAT_R16G16B16A16_SFLOAT},
        {&images.depth, VK_FORMAT_R32_SFLOAT},
        {&images.motion, VK_FORMAT_R16G16B16A16_SFLOAT},
        {&images.reactive, VK_FORMAT_R32_SFLOAT},
        {&images.albedo, VK_FORMAT_R16G16B16A16_SFLOAT},
        {&images.specular, VK_FORMAT_R16G16B16A16_SFLOAT},
        {&images.normals, VK_FORMAT_R16G16B16A16_SFLOAT},
        {&images.layer, VK_FORMAT_R16G16B16A16_SFLOAT},
        {&images.output, VK_FORMAT_R16G16B16A16_SFLOAT},
    }};
    const uint32_t width = render_size.width;
    const uint32_t height = render_size.height;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    // the emitters' corners (drawn pixels): the middle one, then `spots` on a lattice
    std::vector<std::array<uint32_t, 2>> emitters;
    if (scene.emitter > 0.0F) {
        if (scene.spots == 0) {
            emitters.push_back({(width - scene.patch) / 2, (height - scene.patch) / 2});
        } else {
            const auto columns = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(scene.spots))));
            const uint32_t rows = (scene.spots + columns - 1) / columns;
            for (uint32_t spot = 0; spot < scene.spots; ++spot) {
                emitters.push_back({((spot % columns) * 2 + 1) * width / (columns * 2),
                                    ((spot / columns) * 2 + 1) * height / (rows * 2)});
            }
        }
    }
    const auto emitter_near = [&](double x, double y, double reach) {
        for (const auto& corner : emitters) {
            const double cx = static_cast<double>(corner[0]) + (static_cast<double>(scene.patch) * 0.5);
            const double cy = static_cast<double>(corner[1]) + (static_cast<double>(scene.patch) * 0.5);
            if (std::max(std::abs(x - cx), std::abs(y - cy)) < reach) {
                return true;
            }
        }
        return false;
    };
    const double half_patch = static_cast<double>(scene.patch) * 0.5;
    const double kept_away = 3.0 * static_cast<double>(scene.patch);
    std::vector<float> lit(pixels, 0.0F); // (each pixel's light without noise)
    std::vector<float> albedo(pixels * 4, 0.0F);
    std::vector<float> normals(pixels * 4, 0.0F);
    std::vector<float> zeros(pixels * 4, 0.0F);
    const std::vector<float> depth(pixels, 0.5F);
    // (round DD) the transparency layer: its square, in the layer image's own rows (the output's width when it is whole)
    const uint32_t layer_width = scene.layer_whole ? kWidth : width;
    const uint32_t layer_height = scene.layer_whole ? kHeight : height;
    const double layer_cx = kRrLayerAt[0] * static_cast<double>(width);
    const double layer_cy = kRrLayerAt[1] * static_cast<double>(height);
    std::vector<float> layer(static_cast<std::size_t>(layer_width) * layer_height * 4, 0.0F);
    if (scene.layer_light > 0.0F) {
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const double off_x = std::abs(static_cast<double>(x) + 0.5 - layer_cx);
                const double off_y = std::abs(static_cast<double>(y) + 0.5 - layer_cy);
                if (std::max(off_x, off_y) >= half_patch) {
                    continue;
                }
                const std::size_t index = ((static_cast<std::size_t>(y) * layer_width) + x) * 4;
                core::at(layer, index) = scene.layer_light;
                core::at(layer, index + 1) = scene.layer_light;
                core::at(layer, index + 2) = scene.layer_light;
                core::at(layer, index + 3) = 1.0F;
            }
        }
    }
    std::vector<float> reactive(pixels, 0.0F);
    std::vector<uint8_t> emitting(pixels, 0);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t index = (static_cast<std::size_t>(y) * width) + x;
            const float a = (((x / kRrChecker) + (y / kRrChecker)) % 2U) == 0U ? kRrAlbedoDark : kRrAlbedoLight;
            const bool on = emitter_near(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5, half_patch);
            core::at(emitting, index) = on ? 1 : 0;
            if (on && scene.route == 2) {
                core::at(reactive, index) = 0.9F;
            }
            core::at(lit, index) = on ? scene.emitter : a * scene.level;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                core::at(albedo, (index * 4) + channel) = a;
            }
            core::at(albedo, (index * 4) + 3) = 1.0F;
            core::at(normals, (index * 4) + 2) = -1.0F; // (facing the camera; Direct3D's view space: z forward)
            core::at(normals, (index * 4) + 3) = 1.0F;  // (roughness)
        }
    }
    uint32_t seed = 12345U;
    const auto next_unit = [&seed]() {
        seed = (seed * 1664525U) + 1013904223U;
        return (static_cast<double>(seed >> 8U) + 0.5) / 16777216.0;
    };
    std::vector<float> colour(pixels * 4, 0.0F);
    double sum_in = 0.0;
    std::size_t count_in = 0;
    float scale = 1.0F;
    uint32_t made_frames = 0;
    std::array<float, 2> jitter_now{}; // (round SUBPIX: the frame's jitter, for the splat's place)
    // (round RRLAYER) the net: whether a point of the drawn plane is on a strand, its coverage of a footprint (4 x 4
    // points over a square `side` wide from (x, y)), and of drawn pixel (x, y) as this frame draws it (the jitter: pixel
    // x shows the scene at x + jitter - the splat's convention above) or resolved over the jitter's phases
    const uint32_t net_phases = render::vulkan::upscale_jitter_phases(1.0F / ratio);
    const auto on_strand = [](double x, double y) {
        const double u = x - (kRrNetPitch * std::floor(x / kRrNetPitch));
        const double v = y - (kRrNetPitch * std::floor(y / kRrNetPitch));
        return u < kRrNetStrand || v < kRrNetStrand;
    };
    const auto net_inside = [&](double x, double y) {
        return x >= kRrNetRect[0] * width && y >= kRrNetRect[1] * height && x < kRrNetRect[2] * width &&
               y < kRrNetRect[3] * height;
    };
    const auto coverage = [&](double x, double y, double side) {
        int hits = 0;
        for (int k = 0; k < 16; ++k) {
            const double px = x + ((static_cast<double>(k % 4) + 0.5) * side / 4.0);
            const double py = y + ((static_cast<double>(k / 4) + 0.5) * side / 4.0);
            hits += net_inside(px, py) && on_strand(px, py) ? 1 : 0;
        }
        return static_cast<float>(hits) / 16.0F * kRrNetAlpha;
    };
    // the floor's albedo over a footprint (its checker, 4 x 4 points)
    const auto checker_over = [](double x, double y, double side) {
        double sum = 0.0;
        for (int k = 0; k < 16; ++k) {
            const double px = std::max(0.0, x + ((static_cast<double>(k % 4) + 0.5) * side / 4.0));
            const double py = std::max(0.0, y + ((static_cast<double>(k / 4) + 0.5) * side / 4.0));
            const auto cx = static_cast<uint32_t>(px) / kRrChecker;
            const auto cy = static_cast<uint32_t>(py) / kRrChecker;
            sum += static_cast<double>(((cx + cy) % 2U) == 0U ? kRrAlbedoDark : kRrAlbedoLight);
        }
        return static_cast<float>(sum / 16.0);
    };
    const auto net_alpha = [&](uint32_t x, uint32_t y) {
        if (scene.net == RrNet::kLayerResolved) {
            float sum = 0.0F;
            for (uint32_t phase = 0; phase < net_phases; ++phase) {
                const std::array<float, 2> j = render::vulkan::upscale_jitter(phase, net_phases);
                sum += coverage(static_cast<double>(x) + static_cast<double>(j[0]), static_cast<double>(y) + static_cast<double>(j[1]), 1.0);
            }
            return sum / static_cast<float>(net_phases);
        }
        return coverage(static_cast<double>(x) + static_cast<double>(jitter_now[0]),
                        static_cast<double>(y) + static_cast<double>(jitter_now[1]), 1.0);
    };
    if (scene.net_scene) {
        jitter_now = render::vulkan::upscale_jitter(0, net_phases);
    }
    const auto make_colour = [&]() {
        const bool lit_now = (made_frames++ % scene.sparse) == 0;
        if (scene.route == 3) {
            std::ranges::fill(layer, 0.0F);
            for (const auto& corner : emitters) {
                // (a sample offset by the jitter sees the scene moved the other way: its place in this frame's pixels)
                const double cx = static_cast<double>(corner[0]) + half_patch - static_cast<double>(jitter_now[0]);
                const double cy = static_cast<double>(corner[1]) + half_patch - static_cast<double>(jitter_now[1]);
                const double flux = static_cast<double>(scene.emitter * scale) * static_cast<double>(scene.patch * scene.patch);
                const auto mx = static_cast<int64_t>(std::floor(cx));
                const auto my = static_cast<int64_t>(std::floor(cy));
                std::array<double, 9> weights{};
                double total = 0.0;
                for (std::size_t k = 0; k < 9; ++k) {
                    const double dx = static_cast<double>(mx + (static_cast<int64_t>(k % 3) - 1)) + 0.5 - cx;
                    const double dy = static_cast<double>(my + (static_cast<int64_t>(k / 3) - 1)) + 0.5 - cy;
                    core::at(weights, k) = std::exp(-2.0 * ((dx * dx) + (dy * dy)));
                    total += core::at(weights, k);
                }
                for (std::size_t k = 0; k < 9; ++k) {
                    const int64_t x = mx + (static_cast<int64_t>(k % 3) - 1);
                    const int64_t y = my + (static_cast<int64_t>(k / 3) - 1);
                    if (x < 0 || y < 0 || x >= static_cast<int64_t>(width) || y >= static_cast<int64_t>(height)) {
                        continue;
                    }
                    const std::size_t at = ((static_cast<std::size_t>(y) * layer_width) + static_cast<std::size_t>(x)) * 4;
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        core::at(layer, at + channel) += static_cast<float>(flux * core::at(weights, k) / total);
                    }
                }
            }
        }
        for (std::size_t index = 0; index < pixels; ++index) {
            float value = core::at(lit, index) * scale;
            if (scene.route == 3 && core::at(emitting, index) != 0) {
                // (the floor's own light under the splatted emitter)
                const auto x = static_cast<uint32_t>(index % width);
                const auto y = static_cast<uint32_t>(index / width);
                value = ((((x / kRrChecker) + (y / kRrChecker)) % 2U) == 0U ? kRrAlbedoDark : kRrAlbedoLight) * scene.level * scale;
            }
            if (core::at(emitting, index) != 0 && scene.route != 3) {
                value = lit_now ? value * static_cast<float>(scene.sparse) : 0.0F;
            }
            if (scene.noisy && core::at(emitting, index) == 0) {
                value *= static_cast<float>(-std::log(next_unit()));
            }
            value = std::min(value, kRrHalfMost);
            if (scene.route == 1 && core::at(emitting, index) != 0) {
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    core::at(layer, (index * 4) + channel) = value;
                }
                core::at(layer, (index * 4) + 3) = 0.0F;
                value = 0.0F;
            }
            for (std::size_t channel = 0; channel < 3; ++channel) {
                core::at(colour, (index * 4) + channel) = value;
            }
            core::at(colour, (index * 4) + 3) = 1.0F;
        }
        if (!scene.net_scene) {
            return;
        }
        const float net_light = kRrNetAlbedo * scene.level * scale;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const std::size_t index = (static_cast<std::size_t>(y) * width) + x;
                const float a = scene.net == RrNet::kNone ? 0.0F : net_alpha(x, y);
                const float floor_flat = (((x / kRrChecker) + (y / kRrChecker)) % 2U) == 0U ? kRrAlbedoDark : kRrAlbedoLight;
                // (the floor too as this frame draws it: its checker over the pixel's footprint where the jitter puts it)
                const float floor_albedo = checker_over(static_cast<double>(x) + static_cast<double>(jitter_now[0]),
                                                        static_cast<double>(y) + static_cast<double>(jitter_now[1]), 1.0);
                const bool layered = scene.net == RrNet::kLayer || scene.net == RrNet::kLayerResolved;
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    float& c = core::at(colour, (index * 4) + channel);
                    c *= floor_albedo / floor_flat;
                    if (layered) {
                        core::at(layer, (static_cast<std::size_t>(y) * layer_width + x) * 4 + channel) = a * net_light;
                    } else {
                        c = (c * (1.0F - a)) + (a * net_light);
                    }
                    core::at(albedo, (index * 4) + channel) =
                        scene.net == RrNet::kColourBlended || scene.net == RrNet::kColourReactive
                            ? (floor_albedo * (1.0F - a)) + (a * kRrNetAlbedo)
                            : floor_albedo;
                }
                if (layered) {
                    core::at(layer, (static_cast<std::size_t>(y) * layer_width + x) * 4 + 3) = a;
                }
                if (scene.net == RrNet::kColourReactive) {
                    core::at(reactive, index) = std::min(a, 0.9F); // (the colour pass's share: vulkan_upscale.cpp)
                }
            }
        }
    };
    bool ok = true;
    {
        const std::scoped_lock lock(state.mutex);
        render::vulkan::finish_work(state);
        for (const auto& [image, format] : made) {
            const bool whole = image == &images.output || (image == &images.layer && scene.layer_whole);
            ok = ok && rr_image(state, image, format, whole ? output : render_size);
        }
        make_colour();
        ok = ok && rr_fill(state, &images.colour, colour) && rr_fill(state, &images.albedo, albedo) &&
             rr_fill(state, &images.normals, normals) && rr_fill(state, &images.specular, zeros) &&
             rr_fill(state, &images.motion, zeros) && rr_fill(state, &images.layer, layer) &&
             rr_fill(state, &images.depth, depth) && rr_fill(state, &images.reactive, reactive);
        const std::vector<float> clear_output(static_cast<std::size_t>(kWidth) * kHeight * 4, 0.0F);
        ok = ok && rr_fill(state, &images.output, clear_output);
    }
    double whole_in = 0.0;
    double near_sum_in = 0.0;
    std::size_t near_count_in = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const auto value = static_cast<double>(core::at(lit, (static_cast<std::size_t>(y) * width) + x));
            whole_in += value;
            if (!emitter_near(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5, kept_away)) {
                sum_in += value;
                ++count_in;
            } else {
                near_sum_in += value;
                ++near_count_in;
            }
        }
    }
    std::string why;
    std::vector<float> averaged;
    std::vector<std::vector<float>> net_frames; // (round RRLAYER: the output of the last kRrNetFrames frames)
    std::unique_ptr<render::vulkan::UpscaleProvider> provider;
    if (ok) {
        const std::scoped_lock lock(state.mutex);
        provider = render::vulkan::make_dlss_provider(state, output, true, &why);
        ok = provider != nullptr;
    }
    if (ok) {
        // a still camera: this frame's and the frame before's the same
        const Rows projection = rows_of(perspective());
        const Rows view = rows_of(identity());
        const Floats16 projection_floats = floats(perspective());
        const Floats16 view_floats = floats(identity());
        const uint32_t phases = render::vulkan::upscale_jitter_phases(1.0F / ratio);
        const int frames = scene.step_at > 0 ? scene.step_at + 1 : kRrFrames;
        for (int frame_index = 0; frame_index < frames && ok; ++frame_index) {
            std::unique_lock lock(state.mutex);
            const bool stepped = scene.step_at > 0 && frame_index >= scene.step_at;
            if (stepped && frame_index == scene.step_at) {
                scale = scene.step;
                make_colour();
                ok = rr_fill(state, &images.colour, colour);
            } else if (scene.drift != 1.0F && frame_index > 0) {
                scale *= scene.drift;
                make_colour();
                ok = rr_fill(state, &images.colour, colour);
            } else if ((scene.noisy || scene.sparse > 1 || scene.route == 3 || scene.net_scene) && frame_index > 0) {
                if (scene.route == 3 || scene.net_scene) {
                    jitter_now = render::vulkan::upscale_jitter(static_cast<uint32_t>(frame_index) % phases, phases);
                }
                make_colour();
                ok = rr_fill(state, &images.colour, colour);
                if (scene.route == 1 || scene.route == 3 || scene.net_scene) {
                    ok = ok && rr_fill(state, &images.layer, layer) && rr_fill(state, &images.albedo, albedo) &&
                         rr_fill(state, &images.reactive, reactive);
                }
            }
            state.motion.before = {.known = true, .view = view_floats, .projection = projection_floats};
            render::vulkan::UpscaleFrame frame;
            frame.colour = &images.colour;
            frame.depth = &images.depth;
            frame.motion = &images.motion;
            frame.reactive = &images.reactive;
            frame.output = &images.output;
            frame.render = render_size;
            frame.output_size = output;
            frame.jitter = render::vulkan::upscale_jitter(static_cast<uint32_t>(frame_index) % phases, phases);
            frame.reset = frame_index == 0;
            frame.pre_exposure = scene.pre_exposure * (scene.drift != 1.0F ? scale : (stepped ? scene.step : 1.0F));
            frame.near_z = static_cast<float>(kNearZ);
            frame.far_z = static_cast<float>(kFarZ);
            frame.vertical_fov = static_cast<float>(2.0 * std::atan(kHalfFovTan));
            frame.view = view;
            frame.projection = projection;
            frame.albedo = &images.albedo;
            frame.specular_albedo = &images.specular;
            frame.normal_roughness = &images.normals;
            frame.transparency = &images.layer;
            ok = ok && state.memory.submit_now([&](VkCommandBuffer commands) {
                frame.commands = commands;
                ok = provider->evaluate(state, frame, &why);
            }) && ok;
            if (scene.net_scene && frame_index >= frames - kRrNetFrames) {
                lock.unlock();
                std::vector<float> one;
                if (read_floats(&images.output, 4, &one)) {
                    net_frames.push_back(std::move(one));
                }
                lock.lock();
            }
            if (scene.sparse > 1 && frame_index >= frames - static_cast<int>(scene.sparse)) {
                lock.unlock();
                std::vector<float> one;
                if (read_floats(&images.output, 4, &one)) {
                    if (averaged.empty()) {
                        averaged.assign(one.size(), 0.0F);
                    }
                    for (std::size_t k = 0; k < one.size(); ++k) {
                        averaged[k] += one[k] / static_cast<float>(scene.sparse);
                    }
                }
            }
        }
    }
    if (!why.empty()) {
        text::print("  note Ray Reconstruction: %s\n", why.c_str());
    }
    std::vector<float> out;
    result.ran = ok && read_floats(&images.output, 4, &out);
    if (!averaged.empty()) {
        out = averaged;
    }
    if (result.ran) {
        result.finite = true;
        for (const float number : out) {
            result.finite = result.finite && std::isfinite(number);
        }
        const auto luma = [&out](std::size_t at) {
            return (0.2126 * static_cast<double>(core::at(out, at))) + (0.7152 * static_cast<double>(core::at(out, at + 1))) +
                   (0.0722 * static_cast<double>(core::at(out, at + 2)));
        };
        double sum_out = 0.0;
        std::size_t count_out = 0;
        double whole_out = 0.0;
        double near_sum_out = 0.0;
        std::size_t near_count_out = 0;
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                const double drawn_x = (static_cast<double>(x) + 0.5) * static_cast<double>(ratio);
                const double drawn_y = (static_cast<double>(y) + 0.5) * static_cast<double>(ratio);
                const double value = luma(((static_cast<std::size_t>(y) * kWidth) + x) * 4);
                whole_out += value;
                if (!emitter_near(drawn_x, drawn_y, kept_away)) {
                    sum_out += value;
                    ++count_out;
                } else {
                    near_sum_out += value;
                    ++near_count_out;
                }
            }
        }
        result.floor_in = count_in > 0 ? sum_in * static_cast<double>(scale) / static_cast<double>(count_in) : 0.0;
        result.floor_out = count_out > 0 ? sum_out / static_cast<double>(count_out) : 0.0;
        result.frame_in = whole_in * static_cast<double>(scale) / static_cast<double>(pixels);
        result.frame_out = whole_out / (static_cast<double>(kWidth) * kHeight);
        result.near_in = near_count_in > 0 ? near_sum_in * static_cast<double>(scale) / static_cast<double>(near_count_in) : 0.0;
        result.near_out = near_count_out > 0 ? near_sum_out / static_cast<double>(near_count_out) : 0.0;
        const auto output_pixel = [](double x, double y) {
            return ((static_cast<std::size_t>(y) * kWidth) + static_cast<std::size_t>(x)) * 4;
        };
        result.layer_at = luma(output_pixel(layer_cx / ratio, layer_cy / ratio));
        result.layer_ghost = luma(output_pixel(layer_cx, layer_cy));
        if (!emitters.empty()) {
            const auto& corner = emitters.front();
            const auto cx = static_cast<std::size_t>((static_cast<double>(corner[0]) + half_patch) / ratio);
            const auto cy = static_cast<std::size_t>((static_cast<double>(corner[1]) + half_patch) / ratio);
            result.patch_out = luma(((cy * kWidth) + cx) * 4);
        }
    }
    if (result.ran && net_frames.size() >= 2) {
        // (round RRLAYER) the net's output pixels (4 output pixels inside its rectangle)
        const auto x0 = static_cast<uint32_t>(std::ceil(kRrNetRect[0] * width / ratio)) + 4;
        const auto y0 = static_cast<uint32_t>(std::ceil(kRrNetRect[1] * height / ratio)) + 4;
        const auto x1 = static_cast<uint32_t>(kRrNetRect[2] * width / ratio) - 4;
        const auto y1 = static_cast<uint32_t>(kRrNetRect[3] * height / ratio) - 4;
        const uint32_t w = x1 - x0;
        const uint32_t h = y1 - y0;
        const auto count = static_cast<double>(net_frames.size());
        const auto frame_luma = [](const std::vector<float>& frame, uint32_t x, uint32_t y) {
            const std::size_t at = ((static_cast<std::size_t>(y) * kWidth) + x) * 4;
            return (0.2126 * static_cast<double>(core::at(frame, at))) + (0.7152 * static_cast<double>(core::at(frame, at + 1))) +
                   (0.0722 * static_cast<double>(core::at(frame, at + 2)));
        };
        std::vector<double> mean(static_cast<std::size_t>(w) * h, 0.0);
        std::vector<double> deviation(mean.size(), 0.0);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                double sum = 0.0;
                double squares = 0.0;
                for (const auto& frame : net_frames) {
                    const double value = frame_luma(frame, x0 + x, y0 + y);
                    sum += value;
                    squares += value * value;
                }
                const std::size_t at = (static_cast<std::size_t>(y) * w) + x;
                core::at(mean, at) = sum / count;
                core::at(deviation, at) = std::sqrt(std::max(0.0, (squares / count) - (core::at(mean, at) * core::at(mean, at))));
            }
        }
        const auto top = [](std::vector<double> values) {
            std::ranges::sort(values);
            return values.empty() ? 0.0 : core::at(values, (values.size() * 99) / 100);
        };
        double sum = 0.0;
        for (const double d : deviation) {
            sum += d;
        }
        result.net_std = sum / static_cast<double>(deviation.size());
        result.net_std_top = top(deviation);
        std::vector<double> blocks;
        for (uint32_t by = 0; by + 16 <= h; by += 16) {
            for (uint32_t bx = 0; bx + 16 <= w; bx += 16) {
                double block_sum = 0.0;
                double block_squares = 0.0;
                for (const auto& frame : net_frames) {
                    double block = 0.0;
                    for (uint32_t y = by; y < by + 16; ++y) {
                        for (uint32_t x = bx; x < bx + 16; ++x) {
                            block += frame_luma(frame, x0 + x, y0 + y);
                        }
                    }
                    block /= 256.0;
                    block_sum += block;
                    block_squares += block * block;
                }
                const double block_mean = block_sum / count;
                blocks.push_back(std::sqrt(std::max(0.0, (block_squares / count) - (block_mean * block_mean))));
            }
        }
        result.net_block_top = top(blocks);
        // the true picture: the floor (its checker, unjittered as given) under the net's coverage of each output pixel
        std::vector<double> truth(mean.size(), 0.0);
        const double net_light = static_cast<double>(kRrNetAlbedo * scene.level);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const double dx = static_cast<double>(x0 + x) * static_cast<double>(ratio);
                const double dy = static_cast<double>(y0 + y) * static_cast<double>(ratio);
                const double a = static_cast<double>(coverage(dx, dy, static_cast<double>(ratio)));
                const auto floor_albedo = static_cast<double>(checker_over(dx, dy, static_cast<double>(ratio)));
                core::at(truth, (static_cast<std::size_t>(y) * w) + x) =
                    (floor_albedo * static_cast<double>(scene.level) * (1.0 - a)) + (a * net_light);
            }
        }
        const auto sharpness = [w, h](const std::vector<double>& picture) {
            double total = 0.0;
            std::size_t n = 0;
            for (uint32_t y = 1; y + 1 < h; ++y) {
                for (uint32_t x = 1; x + 1 < w; ++x) {
                    const std::size_t at = (static_cast<std::size_t>(y) * w) + x;
                    total += std::abs((4.0 * core::at(picture, at)) - core::at(picture, at - 1) - core::at(picture, at + 1) -
                                      core::at(picture, at - w) - core::at(picture, at + w));
                    ++n;
                }
            }
            return n > 0 ? total / static_cast<double>(n) : 0.0;
        };
        const auto average = [](const std::vector<double>& picture) {
            double total = 0.0;
            for (const double v : picture) {
                total += v;
            }
            return picture.empty() ? 0.0 : total / static_cast<double>(picture.size());
        };
        result.net_sharp = sharpness(mean);
        result.net_mean = average(mean);
        result.net_true_sharp = sharpness(truth);
        result.net_true_mean = average(truth);
    }
    {
        const std::scoped_lock lock(state.mutex);
        render::vulkan::finish_work(state);
        if (provider) {
            provider->release(state);
        }
        for (const auto& [image, format] : made) {
            if (image->image != VK_NULL_HANDLE) {
                state.memory.destroy_image(image);
            }
        }
    }
    return result;
}

double rr_kept(const RrResult& result) { return result.floor_in > 0.0 ? result.floor_out / result.floor_in : 0.0; }
double rr_ratio(double out, double in) { return in > 0.0 ? out / in : 0.0; }

// (--rr-probe) Ray Reconstruction's floor out / in over the scenes' terms - finding what moves it.
void probe_reconstruction(render::vulkan::Backend& state)
{
    struct Probe {
        const char* name;
        RrScene scene;
    };
    const float old_grey = kRrCameraGrey * std::exp2(-2.8F);
    const std::array<Probe, 46> probes{{
        {"flat 0.18, pre-exposure x 1.01 a frame", {.level = kRrCameraGrey, .drift = 1.01F}},
        {"flat 0.18, pre-exposure x 1/1.01 a frame", {.level = kRrCameraGrey, .drift = 1.0F / 1.01F}},
        {"noisy 0.18, pre-exposure x 1.01 a frame", {.level = kRrCameraGrey, .noisy = true, .drift = 1.01F}},
        {"noisy 0.18, pre-exposure x 1.002 a frame", {.level = kRrCameraGrey, .noisy = true, .drift = 1.002F}},
        {"flat 0.18, pre-exposure x 4 at frame 48", {.level = kRrCameraGrey, .step_at = 48, .step = 4.0F}},
        {"flat 0.18, pre-exposure x 1/4 at frame 48", {.level = kRrCameraGrey, .step_at = 48, .step = 0.25F}},
        {"flat 0.18, nothing changed at frame 48", {.level = kRrCameraGrey, .step_at = 48, .step = 1.0F}},
        {"flat 0.18", {.level = kRrCameraGrey}},
        {"flat 0.026", {.level = old_grey}},
        {"noisy 0.18", {.level = kRrCameraGrey, .noisy = true}},
        {"noisy 0.026", {.level = old_grey, .noisy = true}},
        {"noisy 0.0028", {.level = kRrCameraGrey / 64.0F, .noisy = true}},
        {"flat 0.18, one 24 px emitter 65504", {.level = kRrCameraGrey, .emitter = kRrHalfMost}},
        {"flat 0.026, one 24 px emitter 9200", {.level = old_grey, .emitter = kRrHalfMost / 7.0F}},
        {"flat 0.18, 40 4 px emitters 65504", {.level = kRrCameraGrey, .emitter = kRrHalfMost, .patch = 4, .spots = 40}},
        {"flat 0.026, 40 4 px emitters 9200", {.level = old_grey, .emitter = kRrHalfMost / 7.0F, .patch = 4, .spots = 40}},
        {"flat 0.18, 40 4 px emitters 1000", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40}},
        {"flat 0.18, 40 4 px emitters 30", {.level = kRrCameraGrey, .emitter = 30.0F, .patch = 4, .spots = 40}},
        {"noisy 0.18, 40 4 px emitters 65504", {.level = kRrCameraGrey, .emitter = kRrHalfMost, .patch = 4, .spots = 40, .noisy = true}},
        {"noisy 0.026, 40 4 px emitters 9200", {.level = old_grey, .emitter = kRrHalfMost / 7.0F, .patch = 4, .spots = 40, .noisy = true}},
        {"noisy 0.18, 40 4 px emitters 1000", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40, .noisy = true}},
        // (round AE) small emitters while the camera adapts: the pre-exposure drifting (the game's live meter: ~0.01 %
        // a frame; 0.1 %; 1 %)
        {"flat 0.18, 40 4 px emitters 1000, x 1.0001 a frame", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40, .drift = 1.0001F}},
        {"flat 0.18, 40 4 px emitters 1000, x 1.001 a frame", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40, .drift = 1.001F}},
        {"flat 0.18, 40 4 px emitters 1000, x 1/1.001 a frame", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40, .drift = 1.0F / 1.001F}},
        {"flat 0.18, 40 4 px emitters 1000, x 1.01 a frame", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40, .drift = 1.01F}},
        {"noisy 0.18, 40 4 px emitters 1000, x 1.001 a frame", {.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40, .noisy = true, .drift = 1.001F}},
        {"flat 0.0028, 40 4 px emitters 16, x 1.001 a frame", {.level = kRrCameraGrey / 64.0F, .emitter = 16.0F, .patch = 4, .spots = 40, .drift = 1.001F}},
        {"flat 0.0028, 40 4 px emitters 16", {.level = kRrCameraGrey / 64.0F, .emitter = 16.0F, .patch = 4, .spots = 40}},
        // (round NOBIAS2) small bright emitters seen directly - New Orleans at night: 5 pixels held 80 % of the emission
        // view's light, Ray Reconstruction kept 0.16 of it -, a pixel or two wide, lit in some frames only, given in the
        // colour, in the transparency layer, or with the bias-current-colour hint
        {"flat 0.18, 40 1 px emitters 100", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 1, .spots = 40}},
        {"flat 0.18, 40 2 px emitters 100", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 2, .spots = 40}},
        {"flat 0.18, 40 2 px emitters 10", {.level = kRrCameraGrey, .emitter = 10.0F, .patch = 2, .spots = 40}},
        {"noisy 0.18, 40 2 px emitters 100", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 2, .spots = 40, .noisy = true}},
        {"noisy 0.05, 40 2 px emitters 100", {.level = 0.05F, .emitter = 100.0F, .patch = 2, .spots = 40, .noisy = true}},
        {"flat 0.18, 40 2 px emitters 100 1 in 4", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 2, .spots = 40, .sparse = 4}},
        {"noisy 0.05, 40 2 px emitters 100 1 in 4", {.level = 0.05F, .emitter = 100.0F, .patch = 2, .spots = 40, .noisy = true, .sparse = 4}},
        {"noisy 0.05, 40 4 px emitters 30", {.level = 0.05F, .emitter = 30.0F, .patch = 4, .spots = 40, .noisy = true}},
        {"flat 0.18, 40 2 px emitters 100 LAYER", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 2, .spots = 40, .route = 1}},
        {"flat 0.18, 40 1 px emitters 100 LAYER", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 1, .spots = 40, .route = 1}},
        {"noisy 0.05, 40 2 px emitters 100 1 in 4 LAYER", {.level = 0.05F, .emitter = 100.0F, .patch = 2, .spots = 40, .noisy = true, .route = 1, .sparse = 4}},
        {"flat 0.18, 40 2 px emitters 100 REACTIVE", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 2, .spots = 40, .route = 2}},
        {"flat 0.18, 40 1 px emitters 100 REACTIVE", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 1, .spots = 40, .route = 2}},
        {"noisy 0.05, 40 2 px emitters 100 1 in 4 REACTIVE", {.level = 0.05F, .emitter = 100.0F, .patch = 2, .spots = 40, .noisy = true, .route = 2, .sparse = 4}},
        // (round SUBPIX) as the splat pass gives them (vulkan_restir_di.cpp): what Ray Reconstruction keeps
        {"flat 0.18, 40 1 px emitters 100 SPLAT", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 1, .spots = 40, .route = 3}},
        {"flat 0.18, 40 2 px emitters 100 SPLAT", {.level = kRrCameraGrey, .emitter = 100.0F, .patch = 2, .spots = 40, .route = 3}},
        {"noisy 0.05, 40 1 px emitters 100 SPLAT", {.level = 0.05F, .emitter = 100.0F, .patch = 1, .spots = 40, .noisy = true, .route = 3}},
        {"noisy 0.05, 40 2 px emitters 100 SPLAT", {.level = 0.05F, .emitter = 100.0F, .patch = 2, .spots = 40, .noisy = true, .route = 3}},
    }};
    for (const Probe& probe : probes) {
        const RrResult result = rr_floor(state, probe.scene);
        // (round SUBPIX) the emitters' own light kept: the frame's light over the floor's, out / in (a splat's spread
        // reaches past the 1 px emitters' near window)
        const double emitters_in = result.frame_in - result.floor_in;
        text::print("  probe %-52s floor in %.5f out %.5f: out / in %.3f; frame %.3f, near the emitters %.3f, the emitters' "
                    "light %.3f%s\n",
                    probe.name, result.floor_in, result.floor_out, rr_kept(result), rr_ratio(result.frame_out, result.frame_in),
                    rr_ratio(result.near_out, result.near_in),
                    emitters_in > 1e-9 ? (result.frame_out - result.floor_out) / emitters_in : 0.0,
                    result.finite ? "" : " (NOT FINITE)");
    }
}

// (--rr-net, round RRLAYER) a see-through net over the floor, still camera, by how it reaches Ray Reconstruction: its
// pixels' and blocks' temporal deviation, its sharpness and mean against its true picture.
void probe_net(render::vulkan::Backend& state)
{
    struct NetProbe {
        const char* name;
        RrNet net;
        bool noisy;
    };
    for (const NetProbe& probe : std::array<NetProbe, 12>{{
             {"net in the colour, albedo blended, its reactive share", RrNet::kColourReactive, false},
             {"noisy floor, net in the colour, reactive share", RrNet::kColourReactive, true},
             {"no net (the floor alone)", RrNet::kNone, false},
             {"net in the transparency layer, as drawn", RrNet::kLayer, false},
             {"net in the transparency layer, resolved", RrNet::kLayerResolved, false},
             {"net in the colour, albedo blended", RrNet::kColourBlended, false},
             {"net in the colour, the floor's albedo", RrNet::kColourFloor, false},
             {"noisy floor, no net", RrNet::kNone, true},
             {"noisy floor, net in the layer, as drawn", RrNet::kLayer, true},
             {"noisy floor, net in the layer, resolved", RrNet::kLayerResolved, true},
             {"noisy floor, net in the colour, albedo blended", RrNet::kColourBlended, true},
             {"noisy floor, net in the colour, floor's albedo", RrNet::kColourFloor, true},
         }}) {
        const RrResult result = rr_floor(state, {.level = kRrCameraGrey, .noisy = probe.noisy, .net = probe.net, .net_scene = true});
        text::print("  net %-48s std %.5f p99 %.5f block p99 %.5f; sharpness %.5f (true %.5f); mean %.5f (true %.5f)%s\n",
                    probe.name, result.net_std, result.net_std_top, result.net_block_top, result.net_sharp,
                    result.net_true_sharp, result.net_mean, result.net_true_mean, result.finite ? "" : " (NOT FINITE)");
    }
}

// Ray Reconstruction keeps a still lit floor's light at the level the camera's pre-exposure puts it (rt_daylight.h
// pre_exposure_for: the camera's, round RX) and below it (round LG's night: ~3 stops under; 6) - its input's level alone
// doesn't cost it light; an emitter written at the 16-bit floats' largest value (what every write past their range
// holds) comes out finite and over white, the floor around it kept (but for a faint dark halo).
void check_reconstruction_levels(render::vulkan::Backend& state, Tally* tally)
{
    for (const float stops_under : {0.0F, 2.8F, 6.0F}) {
        const float level = kRrCameraGrey * std::exp2(-stops_under);
        const RrResult result = rr_floor(state, {.level = level, .pre_exposure = kRrNightPreExposure * std::exp2(-stops_under)});
        const double kept = rr_kept(result);
        const std::string line = text::format("Ray Reconstruction on a still lit floor at %.4g (%.1f stops under the camera's "
                                              "grey): out / in %.3f",
                                              static_cast<double>(level), static_cast<double>(stops_under), kept);
        tally->check(result.ran && result.finite && std::abs(kept - 1.0) <= kRrKeepTolerance, line);
    }
    // (round AE) small bright emitters (40 of 4 px, ~12 stops over the floor) while the camera adapts - the pre-exposure
    // and the light x 1.001 a frame (10 x the game's live meter at night): the drift costs the frame's light, the floor's
    // and the emitters' surroundings' at most kRrDriftTolerance against the same scene held still (what Ray
    // Reconstruction keeps of 4 px emitters at all - ~0.89 of their light, still or drifting - is its own and printed)
    {
        const RrScene still{.level = kRrCameraGrey, .emitter = 1000.0F, .patch = 4, .spots = 40};
        RrScene drifting = still;
        drifting.drift = 1.001F;
        const RrResult held = rr_floor(state, still);
        const RrResult moving = rr_floor(state, drifting);
        const double frame_held = rr_ratio(held.frame_out, held.frame_in);
        const double frame_moving = rr_ratio(moving.frame_out, moving.frame_in);
        const double near_held = rr_ratio(held.near_out, held.near_in);
        const double near_moving = rr_ratio(moving.near_out, moving.near_in);
        tally->check(held.ran && moving.ran && held.finite && moving.finite &&
                         std::abs(rr_kept(moving) - 1.0) <= kRrKeepTolerance &&
                         std::abs((frame_moving / frame_held) - 1.0) <= kRrDriftTolerance &&
                         std::abs((near_moving / near_held) - 1.0) <= kRrDriftTolerance,
                     text::format("40 small emitters while the pre-exposure drifts 0.1 %% a frame: out / in - the frame "
                                  "%.3f (held still %.3f), near the emitters %.3f (%.3f), the floor %.3f",
                                  frame_moving, frame_held, near_moving, near_held, rr_kept(moving)));
    }
    const RrResult emitter = rr_floor(state, {.emitter = kRrHalfMost});
    const double kept = rr_kept(emitter);
    tally->check(emitter.ran && emitter.finite && emitter.patch_out >= kRrToneWhite &&
                     std::abs(kept - 1.0) <= kRrHaloTolerance,
                 text::format("an emitter at the 16-bit floats' largest value (%.0f) beside the floor: out finite, its "
                              "centre %.0f (white: over %.0f), the floor around it out / in %.3f",
                              static_cast<double>(kRrHalfMost), emitter.patch_out, static_cast<double>(kRrToneWhite), kept));
}

// (round DD) The transparency layer is laid over the output once, where its transparencies are: given as an image of
// exactly the drawn size, its square shows at its place scaled to the output and nowhere else (BO at night: every light
// cone shown twice, the second at drawn / output of its place - the layer was the colour target's image, the output's
// size, with the view in its top-left, tagged with that sub-rectangle: DLSS-RR showed it at its place and again, the whole
// image laid over the output - measured: 6.0 at the place, 2.1 at the ghost). An image of another size isn't given to it
// at all (UpscaleFrame::transparency: exactly the drawn size): no square anywhere, no ghost.
void check_reconstruction_layer(render::vulkan::Backend& state, Tally* tally)
{
    constexpr float kLayerLight = 8.0F;
    const RrResult exact = rr_floor(state, {.layer_light = kLayerLight});
    tally->check(exact.ran && exact.finite && exact.layer_at >= 0.5 * kLayerLight && exact.layer_ghost < 1.0,
                 text::format("a transparency layer of the drawn size: its square (%.1f) out %.2f at its place, %.3f where "
                              "a whole-image layer would show it again",
                              static_cast<double>(kLayerLight), exact.layer_at, exact.layer_ghost));
    // (round RRLAYER) a see-through net over the still floor, drawn at each frame's jitter: in the colour with its material
    // blended into the albedo guide (the game's see-through surfaces now - vulkan_surface_light.h surface_light_guide_over)
    // its pixels move about as little as the floor's alone (within kRrNetStill x); in the transparency layer (before) Ray
    // Reconstruction lays it over each output frame without a history - printed, not checked: what the driver's model
    // does with its layer
    {
        constexpr double kRrNetStill = 2.0;
        const RrResult floor_alone = rr_floor(state, {.net = RrNet::kNone, .net_scene = true});
        const RrResult in_colour = rr_floor(state, {.net = RrNet::kColourBlended, .net_scene = true});
        const RrResult in_layer = rr_floor(state, {.net = RrNet::kLayer, .net_scene = true});
        tally->check(floor_alone.ran && in_colour.ran && in_colour.finite && floor_alone.net_std > 0.0 &&
                         in_colour.net_std <= kRrNetStill * floor_alone.net_std,
                     text::format("a still see-through net in the colour, its albedo in the guide: its pixels' deviation "
                                  "%.5f (99th percentile %.5f) against the floor alone's %.5f (%.5f); in the transparency "
                                  "layer %.5f (%.5f)",
                                  in_colour.net_std, in_colour.net_std_top, floor_alone.net_std, floor_alone.net_std_top,
                                  in_layer.net_std, in_layer.net_std_top));
    }
    const RrResult whole = rr_floor(state, {.layer_light = kLayerLight, .layer_whole = true});
    tally->check(whole.ran && whole.finite && whole.layer_at < 1.0 && whole.layer_ghost < 1.0,
                 text::format("a transparency layer of the output's size (the view in its top-left) isn't given: out %.3f "
                              "at the square's place, %.3f at its drawn coordinates",
                              whole.layer_at, whole.layer_ghost));
}

// (round RR1) Who denoises a view's light: the rule, and the decision it reads as the frames are really drawn.
void check_denoiser_choice(render::Gpu& gpu, const Options& options, const Targets& targets, const Buffers& buffers,
                           render::vulkan::UpscaleSettings settings, Tally* tally)
{
    namespace vk = render::vulkan;
    using vk::Denoiser;
    // the rule (layer 0: the opaque surfaces; layer 1: the front layer)
    tally->check(vk::denoiser_takes_layer(Denoiser::kAuto, false, 0) && !vk::denoiser_takes_layer(Denoiser::kAuto, true, 0) &&
                     vk::denoiser_takes_layer(Denoiser::kAuto, true, 0, true),
                 "the rule, auto: ours where Ray Reconstruction doesn't denoise the view, not where it does (an "
                 "experiment's switch aside)");
    tally->check(vk::denoiser_takes_layer(Denoiser::kOurs, false, 0) && vk::denoiser_takes_layer(Denoiser::kOurs, true, 0) &&
                     !vk::denoiser_takes_layer(Denoiser::kRr, false, 0) && !vk::denoiser_takes_layer(Denoiser::kRr, true, 0) &&
                     !vk::denoiser_takes_layer(Denoiser::kRr, true, 0, true),
                 "the rule, ours: always; rr: never");
    bool front = true;
    for (const Denoiser setting : {Denoiser::kAuto, Denoiser::kRr, Denoiser::kOurs}) {
        front = front && vk::denoiser_takes_layer(setting, false, 1) && vk::denoiser_takes_layer(setting, true, 1);
    }
    tally->check(front, "the rule: the front layer is our denoiser's under every setting");
    // (ReSTIR DI's history follows the same decision: the long average is taken once - vulkan_restir_di.h)
    tally->check(vk::restir_di_history(vk::denoiser_takes_layer(Denoiser::kAuto, true, 0)) == vk::kRestirHistoryAlone &&
                     vk::restir_di_history(vk::denoiser_takes_layer(Denoiser::kAuto, false, 0)) == vk::kRestirHistoryDenoised &&
                     vk::restir_di_history(vk::denoiser_takes_layer(Denoiser::kAuto, true, 1)) == vk::kRestirHistoryDenoised &&
                     vk::restir_di_history(vk::denoiser_takes_layer(Denoiser::kRr, false, 0)) == vk::kRestirHistoryAlone &&
                     vk::kRestirHistoryAlone > vk::kRestirHistoryDenoised,
                 "the rule: ReSTIR DI's reservoirs keep the long history where our denoiser isn't behind the layer, the "
                 "short one where it is");
    // the decision, read inside the views
    ProbeListener probe;
    render::rt::add_view_listener(&probe);
    const auto frames = [&](int count) {
        for (int frame = 0; frame < count; ++frame) {
            draw_frame(gpu, targets, SceneKind::kBars, kBefore, buffers, false);
        }
        return view_probe().reconstructs;
    };
    const auto recent = [] {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        return vk::ray_reconstruction_recent(state);
    };
    constexpr int kSettled = 4;
    settings.ray_reconstruction = true;
    settings.denoiser = Denoiser::kAuto;
    const bool reconstructing = options.dlss && vk::ray_reconstruction_ready();
    vk::set_upscale_settings(settings);
    const bool first = frames(1);
    const bool settled = frames(kSettled);
    const uint64_t passes = vk::upscale_passes();
    const char* name = vk::upscale_provider_name();
    if (reconstructing) {
        tally->check(!first, "DLSS with Ray Reconstruction, the provider's first view (drawn before the scale): not Ray "
                             "Reconstruction's");
        tally->check(settled && recent() && passes > 0, "... its views after: Ray Reconstruction's (auto: ReSTIR's light "
                                                        "goes to it, ours stands aside)");
        // a view drawn whole while the scale is asked: a split view
        draw_whole() = true;
        const bool split = frames(kSettled);
        tally->check(!split && vk::upscale_passes() == passes,
                     "a view drawn whole while the scale is asked (a split view): not upscaled, not Ray Reconstruction's");
        draw_whole() = false;
        tally->check(frames(2), "... and the frame's one viewport after it: Ray Reconstruction's again");
        settings.denoiser = Denoiser::kRr;
        vk::set_upscale_settings(settings);
        tally->check(!frames(1) && frames(kSettled), "denoiser=rr: Ray Reconstruction's (from the second view)");
        settings.denoiser = Denoiser::kOurs;
        vk::set_upscale_settings(settings);
        tally->check(!frames(kSettled) && !recent() && vk::upscale_passes() > passes,
                     "denoiser=ours: DLSS upscales, no view is Ray Reconstruction's");
        settings.denoiser = Denoiser::kAuto;
        settings.ray_reconstruction = false;
        vk::set_upscale_settings(settings);
        tally->check(!frames(kSettled) && !recent(), "DLSS with ray_reconstruction=0: no view is Ray Reconstruction's");
    } else {
        tally->check(!first && !settled && !recent() && passes > 0,
                     text::format("%s with ray_reconstruction=1 asked: it upscales, no view is Ray Reconstruction's",
                                  name != nullptr ? name : "no provider"));
    }
    vk::set_upscale_settings({});
    tally->check(!frames(2) && !recent(), "the upscaler turned off: no view is Ray Reconstruction's");
    render::rt::remove_view_listener(&probe);
}

enum class Opened : uint8_t { kYes, kNoDevice };

Opened open_device(const Options& options, SDL_Window* window, const render::vulkan::UpscaleSettings& settings)
{
    render::vulkan::ContextOptions context_options{.validation = options.validation,
                                                   .device_index = options.device,
                                                   .on_message = print_line};
    render::vulkan::set_upscale_settings(settings); // (before the device: its depth made samplable)
    context_options.additions = render::vulkan::upscale_context_additions();
    render::vulkan::set_context_options(context_options, window);
    render::GpuContext& context = render::vulkan::gpu_context();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return Opened::kNoDevice;
    }
    const render::vulkan::Backend& state = render::vulkan::backend();
    text::print("validation layer: %s\n", state.context.validation_on() ? "on" : "off (not installed, or not asked for)");
    context.configure({.width = kWidth,
                       .height = kHeight,
                       .windowed = true,
                       .vsync = false,
                       .samples = 0,
                       .sample_quality = 0,
                       .colour_format = value::kFormatX8R8G8B8,
                       .depth_format = value::kFormatD24S8});
    const long made = context.create_device(
        {.width = kWidth, .height = kHeight, .hardware_vertices = true, .samples = 0, .sample_quality = 0});
    if (made != value::kResultOk) {
        text::print("create_device failed (%ld)\n", made);
        context.shutdown();
        return Opened::kNoDevice;
    }
    context.mark_ready();
    render::vulkan::finish_streamline_set_up(); // (round FASTBOOT: DLSS from the first frame)
    text::print("device: %s\n", context.adapter().description.data());
    return Opened::kYes;
}

int run(const Options& options, SDL_Window* window)
{
    render::vulkan::UpscaleSettings settings{.upscaler = options.dlss ? render::vulkan::Upscaler::kDlss
                                                                      : render::vulkan::Upscaler::kFsr,
                                             .quality = render::vulkan::UpscaleQuality::kQuality};
    if (!render::vulkan::parse_upscale_quality(options.quality, &settings.quality)) {
        text::print("--quality %s isn't a quality\n", options.quality.c_str());
        return 1;
    }
    if (open_device(options, window, settings) == Opened::kNoDevice) {
        return render::vulkan::loader_version() == 0 ? 2 : 1;
    }
    Tally tally;
    check_jitter(&tally);
    render::Gpu& gpu = render::vulkan::gpu();
    Targets targets;
    Buffers buffers;
    const bool made = make_targets(gpu, kWidth, kHeight, &targets);
    buffers.skin = make_dynamic_buffer(gpu, triangles(kSkinBefore, identity()).size());
    tally.check(made && buffers.skin != nullptr, "the targets and buffers made");
    int result = 1;
    if (made) {
        // is there an upscaler for this device?
        draw_frame(gpu, targets, SceneKind::kMotion, kBefore, buffers, false);
        const char* provider = render::vulkan::upscale_provider_name();
        text::print("upscaler: %s\n", provider != nullptr ? provider : "none");
        if (provider == nullptr) {
            text::print("no upscaler runs on this device in this build - nothing more to check\n");
            result = 2;
        } else {
            check_motion(gpu, targets, buffers, &tally);
            check_round_trip(gpu, options, targets, buffers, settings, &tally);
            check_denoiser_choice(gpu, options, targets, buffers, settings, &tally); // (round RR1)
            if (options.dlss && render::vulkan::ray_reconstruction_ready()) {
                render::vulkan::set_upscale_settings(settings); // (the quality the provider reads)
                if (options.rr_probe) {
                    probe_reconstruction(render::vulkan::backend());
                }
                if (options.rr_net) {
                    probe_net(render::vulkan::backend());
                }
                check_reconstruction_levels(render::vulkan::backend(), &tally);
                check_reconstruction_layer(render::vulkan::backend(), &tally);
                render::vulkan::set_upscale_settings({});
            }
        }
    }
    if (buffers.skin != nullptr) {
        gpu.release_vertex_buffer(buffers.skin);
    }
    release_targets(gpu, targets);
    render::vulkan::set_upscale_settings({});
    {
        render::vulkan::Backend& state = render::vulkan::backend();
        const std::scoped_lock lock(state.mutex);
        render::vulkan::finish_work(state);
    }
    render::vulkan::gpu_context().shutdown();
    tally.check(validation_messages() == 0,
                text::format("validation messages: %d (and %d inside the vendor libraries' own passes)",
                             validation_messages(), library_messages()));
    text::print("%d checks passed, %d failed\n", tally.passed, tally.failed);
    if (result == 2 && tally.failed == 0) {
        return 2;
    }
    return tally.failed == 0 ? 0 : 1;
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

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const Options options = read_options(std::span(argv, static_cast<size_t>(argc)));
    text::print("thug2_vulkan_upscale_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
    if (!render::vulkan::open_loader()) {
        text::print("no Vulkan loader (vulkan-1.dll) for this process\n");
        return 2;
    }
    set_log_listener(print_log_line);
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        text::print("SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const int position = window_position(options.display);
    SDL_Window* window = SDL_CreateWindow("thug2 Vulkan upscaling check", static_cast<int>(kWidth), static_cast<int>(kHeight),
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
