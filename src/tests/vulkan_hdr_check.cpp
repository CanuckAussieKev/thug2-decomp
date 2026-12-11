// NOT ORIGINAL - thug2_vulkan_hdr_check.exe: the Vulkan Gpu's HDR targets and tone mapping (gpu_vulkan/vulkan_hdr.h)
// tried on this machine against the curve worked out on the processor (vulkan_hdr.h tone_map_reference).
//
// The device is made with rt_hdr on (its back buffer 16-bit float, reported as X8R8G8B8). Cases:
//   - the curve: a float render target filled through a lock with synthetic colours - every 16-bit float from 0 to 16,
//     random ones up to 8, and not-a-number, both infinities, negatives, the largest float, denormals - then the pass
//     run through rt_scene's listener (rt::world_view_drawn, as draw_viewport calls it) and each channel compared with
//     the reference: within 1/255, never outside 0 - 1, alpha untouched. Settings: the defaults, white point 1 (a clip),
//     exposure +2 and -1.5 stops, ACES, saturation and contrast, white point 4, a grading table (17^3, not the identity);
//   - identity: every value 0 - 1 bit for bit unchanged with white point 1, every value up to the knee with the
//     defaults;
//   - a viewport: only its rectangle mapped, the rest of the target left as it was;
//   - an 8-bit target: no pass, nothing changed; the setting off: no pass;
//   - four samples: a triangle drawn twice with an additive blend (values up to 1.5) over a cleared float target; the
//     resolve keeps the values above 1; after the pass each pixel is the mean of its mapped samples (its coverage found
//     from the resolve before); the target copied into an 8-bit render target (resolved in its own format, then
//     converted) matches the float resolve within one step;
//   - the back buffer: float, its format reported 8-bit; drawn into, mapped, presented; read_front_buffer and the
//     screenshot's read (read_render_target into a system surface) give the mapped colours as bytes;
//   - .cube files: a good one read, a 1D one, a short one and a missing size refused;
//   - (round EX) the camera: the histogram's meter on a uniform day view (middle grey) and a night street with lamp-lit
//     patches (the window leaves them out; with the local exposure and ACES they stay below white), adaptation
//     monotonic, the local exposure against its processor twin (a uniform view unchanged, a log mean kept, an edge
//     not crossed);
//   - (round AE) the meter's source: a view darkened after it at kUpscale metered as drawn; one noisy sample a pixel
//     metered as its light; a still night street pre-exposed by the camera each pass - the reading steady; the camera set
//     by hand - the frame's pre-exposure its exposure.
//   thug2_vulkan_hdr_check [--device N] [--display N] [--no-validation]
// Exit code: 0 when every check passed, 1 when one failed, 2 when this machine has no Vulkan for this process.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/parse_number.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/level_cover.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_white_balance.h"
#include "engine/sys/frame_blend.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_hdr.h"
#include "gpu_vulkan/vulkan_loader.h"
#include "tests/check_window.h"
#include "tests/no_error_dialogs.h"

namespace {

using render::GpuRenderState;
using render::GpuStageState;
using render::GpuSurface;
namespace value = render::gpu_value;
namespace vk = render::vulkan;

constexpr int kWindowWidth = 256;
constexpr int kWindowHeight = 128;
constexpr uint32_t kWidth = 256;
constexpr uint32_t kHeight = 128;
constexpr int kBitsPerByte = 8;
constexpr std::size_t kHalfPixelBytes = 8;
constexpr std::size_t kChannels = 3; // (red, green, blue)
constexpr std::size_t kBytePixelBytes = 4;
constexpr float kStep = 1.0F / 255.0F;
constexpr float kSlack = 1.0e-4F; // (16-bit floats' rounding on top of a step)
constexpr uint16_t kHalfOne = 0x3C00;
constexpr uint16_t kHalfSixteen = 0x4C00;
constexpr float kSixteen = 16.0F;
constexpr uint16_t kHalfEight = 0x4800;
constexpr uint16_t kHalfAlpha = 0x3800; // 0.5: the alpha the pass must leave alone
constexpr uint32_t kSeed = 12345U;
constexpr uint32_t kFvf = 0x044; // XYZRHW | DIFFUSE
constexpr uint32_t kBackground = 0xFF204060;
constexpr uint32_t kTriangleColour = 0xFFC08040; // added twice over the background: red 1.63
constexpr uint32_t kFourSamples = 4;
constexpr uint32_t kLutSize = 17;
constexpr uint32_t kByteMask = 0xFF;
constexpr uint32_t kHighByte = 8;      // (a 16-bit float's second byte)
constexpr uint16_t kHalfSign = 0x8000;
constexpr float kHalfRelative = 1.0F / 1024.0F; // (round F: a 16-bit float's step, relative)
constexpr float kHalfDenormal = 1.0e-6F;        // (... near 0)
constexpr float kByteSteps = 255.0F;
constexpr double kLutBend = 0.8;       // the check's table: green bent by this power,
constexpr double kLutRedScale = 0.9;   // red scaled
constexpr double kLutRedLift = 0.05;   // and lifted
constexpr int kLeastIdentityValues = 10000;
constexpr float kCoverageSlack = 0.05F; // (samples)
constexpr float kAboveOne = 1.4F;
constexpr int kLeastEdges = 100;

struct Options {
    int display = 0;
    int device = -1;
    bool validation = true;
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

// --- 16-bit floats ------------------------------------------------------------------------------------------------

float from_half(uint16_t bits)
{
    constexpr uint32_t kMantissaBits = 10;
    constexpr uint32_t kExponentMask = 0x1F;
    constexpr uint32_t kMantissaMask = 0x3FF;
    constexpr uint32_t kImplicitOne = 0x400;
    constexpr int kSmallestPower = -24; // a denormal's unit: 2^(1 - 15 - 10)
    constexpr int kPowerBias = 25;      // 15 + 10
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

// Where a channel of a pixel is in a float target's bytes.
struct Channel {
    std::size_t pixel = 0;
    std::size_t channel = 0;
};
std::size_t offset_of(Channel at) { return (at.pixel * kHalfPixelBytes) + (at.channel * 2); }

uint16_t half_at(const std::vector<uint8_t>& bytes, Channel at)
{
    const std::size_t first = offset_of(at);
    return static_cast<uint16_t>(core::at(bytes, first) | (core::at(bytes, first + 1) << kHighByte));
}

void put_half(std::span<uint8_t> bytes, Channel at, uint16_t bits)
{
    const std::size_t first = offset_of(at);
    core::at(bytes, first) = static_cast<uint8_t>(bits & kByteMask);
    core::at(bytes, first + 1) = static_cast<uint8_t>(bits >> kHighByte);
}

// The inputs: every value 0 - 16, then the special ones, then random ones up to 8 (an LCG: the same each run).
std::vector<uint16_t> input_values()
{
    std::vector<uint16_t> values;
    for (uint32_t bits = 0; bits <= kHalfSixteen; ++bits) {
        values.push_back(static_cast<uint16_t>(bits));
    }
    for (const uint16_t special : {0x7E00, 0x7C00, 0xFC00, 0xBC00, 0x7BFF, 0x0001, 0x8000, 0xFE00, 0x5BFF}) {
        values.push_back(special);
    }
    uint32_t random = kSeed;
    constexpr uint32_t kMultiplier = 1664525U;
    constexpr uint32_t kIncrement = 1013904223U;
    while (values.size() < static_cast<std::size_t>(kWidth) * kHeight) {
        random = (random * kMultiplier) + kIncrement;
        values.push_back(static_cast<uint16_t>((random >> kHighByte) % (kHalfEight + 1U)));
    }
    return values;
}

// The pixel's three inputs (decorrelated walks through the values).
std::array<uint16_t, 3> pixel_inputs(const std::vector<uint16_t>& values, std::size_t pixel)
{
    constexpr std::size_t kGreenStride = 7919;
    constexpr std::size_t kBlueStride = 15013;
    const std::size_t count = values.size();
    return {core::at(values, pixel % count), core::at(values, (pixel + kGreenStride) % count),
            core::at(values, (pixel + kBlueStride) % count)};
}

// --- the device's targets -------------------------------------------------------------------------------------------

render::rt::ViewDrawn view_of(std::array<uint32_t, 4> rect)
{
    render::rt::ViewDrawn view;
    view.rect = rect;
    view.depth_range = {0.0F, 1.0F};
    return view;
}

GpuSurface* make_target(render::Gpu& gpu, uint32_t format, uint32_t samples, bool lockable)
{
    GpuSurface* surface = nullptr;
    const long made = gpu.create_render_target({.width = kWidth,
                                                .height = kHeight,
                                                .format = format,
                                                .samples = samples,
                                                .quality = 0,
                                                .lockable_or_discard = lockable},
                                               &surface);
    return made == value::kResultOk ? surface : nullptr;
}

// A lockable float target's pixels written.
bool fill(render::Gpu& gpu, GpuSurface* target, const std::vector<uint16_t>& values)
{
    render::GpuLockedRect locked{};
    if (gpu.lock_surface(target, &locked, nullptr, 0) != value::kResultOk) {
        return false;
    }
    const std::span<uint8_t> bytes(static_cast<uint8_t*>(locked.bits), static_cast<std::size_t>(kWidth) * kHeight * kHalfPixelBytes);
    for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kWidth) * kHeight; ++pixel) {
        const std::array<uint16_t, 3> rgb = pixel_inputs(values, pixel);
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            put_half(bytes, {.pixel = pixel, .channel = channel}, core::at(rgb, channel));
        }
        put_half(bytes, {.pixel = pixel, .channel = 3}, kHalfAlpha);
    }
    return gpu.unlock_surface(target) == value::kResultOk;
}

// The pass run on `target` over `rect` through the listener (inside a scene, as the game's frames); passes recorded.
uint64_t run_pass(render::Gpu& gpu, GpuSurface* target, std::array<uint32_t, 4> rect)
{
    gpu.begin_scene();
    gpu.set_render_target(0, target);
    gpu.set_depth_surface(nullptr);
    const uint64_t before = vk::tone_map_passes();
    render::rt::world_view_drawn(view_of(rect));
    const uint64_t passes = vk::tone_map_passes() - before;
    gpu.end_scene();
    return passes;
}

// --- the curve ------------------------------------------------------------------------------------------------------

struct CurveCase {
    const char* name = "";
    vk::HdrSettings settings;
    bool lut = false;
};

// A grading table that is not the identity: channels swapped and bent.
vk::GradeLut test_lut()
{
    std::string cube = "# the check's table\nTITLE \"swap\"\nLUT_3D_SIZE 17\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n";
    const double top = kLutSize - 1;
    for (uint32_t blue = 0; blue < kLutSize; ++blue) {
        for (uint32_t green = 0; green < kLutSize; ++green) {
            for (uint32_t red = 0; red < kLutSize; ++red) {
                cube += text::format("%.6f %.6f %.6f\n", std::pow(green / top, kLutBend), blue / top,
                                     (kLutRedScale * red / top) + kLutRedLift);
            }
        }
    }
    vk::GradeLut lut;
    std::string error;
    if (!vk::parse_cube(cube, &lut, &error)) {
        text::print("  the check's own table refused: %s\n", error.c_str());
    }
    return lut;
}

void apply(const CurveCase& test, const vk::GradeLut& lut)
{
    vk::set_hdr_settings(test.settings);
    vk::set_hdr_lut(test.lut ? lut : vk::GradeLut{});
}

void check_curve(render::Gpu& gpu, const CurveCase& test, const vk::GradeLut& lut, const std::vector<uint16_t>& values,
                 Tally* tally)
{
    text::print("%s:\n", test.name);
    apply(test, lut);
    const vk::ToneParameters parameters = vk::tone_parameters(test.settings);
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    tally->check(target != nullptr && fill(gpu, target, values), "a float target filled");
    if (target == nullptr) {
        return;
    }
    tally->check(run_pass(gpu, target, {0, 0, kWidth, kHeight}) == 1, "the listener recorded the pass");
    std::vector<uint8_t> out;
    const bool read = vk::read_surface(target, &out) && out.size() == static_cast<std::size_t>(kWidth) * kHeight * kHalfPixelBytes;
    tally->check(read, "the target read back");
    if (read) {
        float worst = 0.0F;
        int wrong = 0;
        int outside = 0;
        int alpha = 0;
        for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kWidth) * kHeight; ++pixel) {
            const std::array<uint16_t, 3> in = pixel_inputs(values, pixel);
            const std::array<float, 3> expected = vk::tone_map_reference(
                parameters, test.lut ? &lut : nullptr,
                {from_half(core::at(in, 0)), from_half(core::at(in, 1)), from_half(core::at(in, 2))});
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float got = from_half(half_at(out, {.pixel = pixel, .channel = channel}));
                if (!(got >= 0.0F && got <= 1.0F)) {
                    ++outside;
                    continue;
                }
                const float error = std::abs(got - core::at(expected, channel));
                worst = std::max(worst, error);
                if (error > kStep + kSlack) {
                    if (wrong < 3) {
                        text::print("    pixel %zu channel %zu: in 0x%04X -> %.6f, reference %.6f\n", pixel, channel,
                                    core::at(in, channel), static_cast<double>(got), static_cast<double>(core::at(expected, channel)));
                    }
                    ++wrong;
                }
            }
            alpha += half_at(out, {.pixel = pixel, .channel = 3}) != kHalfAlpha ? 1 : 0;
        }
        tally->check(wrong == 0, text::format("every channel within 1/255 of the reference (%d off; the largest "
                                              "difference %.5f = %.2f steps)",
                                              wrong, static_cast<double>(worst), static_cast<double>(worst * kByteSteps)));
        tally->check(outside == 0, text::format("every channel finite and within 0 - 1 (%d not)", outside));
        tally->check(alpha == 0, text::format("alpha untouched (%d changed)", alpha));
        // the special inputs: not a number and minus infinity give 0, plus infinity white
        const std::array<std::pair<uint16_t, float>, 3> specials{{{0x7E00, 0.0F}, {0xFC00, 0.0F}, {0x7C00, 1.0F}}};
        if (test.settings.saturation == 1.0F && test.settings.contrast == 1.0F && !test.lut &&
            test.settings.tonemap == 0) {
            int special_wrong = 0;
            for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kWidth) * kHeight; ++pixel) {
                const std::array<uint16_t, 3> inputs = pixel_inputs(values, pixel);
                const uint16_t in = core::at(inputs, 0);
                for (const auto& [bits, wanted] : specials) {
                    if (in == bits && std::abs(from_half(half_at(out, {.pixel = pixel, .channel = 0})) - wanted) > kStep) {
                        ++special_wrong;
                    }
                }
            }
            tally->check(special_wrong == 0, "not a number and -infinity shown black, +infinity white");
        }
    }
    gpu.release_surface(target);
}

// (Round F: the input is linear light, encoded once by the pass) Values below the curve's knee come out as the display's
// encoding of their light - [0, 1] with white point 1, [0, knee^2.2] with the defaults - within the target's rounding.
void check_identity(render::Gpu& gpu, float white_point, const std::vector<uint16_t>& values, Tally* tally)
{
    vk::HdrSettings settings{.on = true, .tonemap = 0, .exposure_adapt = 0.0F, .local_exposure = false};
    settings.white_point = white_point;
    vk::set_hdr_settings(settings);
    vk::set_hdr_lut({});
    const float knee = vk::tone_parameters(settings).knee;
    const float linear_knee = render::rt::linear_from_display(knee);
    text::print("the encoding up to %.4f (white point %.2f):\n", static_cast<double>(linear_knee), static_cast<double>(white_point));
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr || !fill(gpu, target, values) || run_pass(gpu, target, {0, 0, kWidth, kHeight}) != 1) {
        tally->check(false, "the pass run");
        if (target != nullptr) {
            gpu.release_surface(target);
        }
        return;
    }
    std::vector<uint8_t> out;
    if (!vk::read_surface(target, &out)) {
        tally->check(false, "the target read back");
        gpu.release_surface(target);
        return;
    }
    int compared = 0;
    int changed = 0;
    for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kWidth) * kHeight; ++pixel) {
        const std::array<uint16_t, 3> in = pixel_inputs(values, pixel);
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float input = from_half(core::at(in, channel));
            if (input >= 0.0F && input <= linear_knee && (core::at(in, channel) & kHalfSign) == 0) {
                ++compared;
                const float want = render::rt::display_from_linear(input);
                const float got = from_half(half_at(out, {.pixel = pixel, .channel = channel}));
                changed += std::abs(got - want) > (want * kHalfRelative) + kHalfDenormal ? 1 : 0;
            }
        }
    }
    tally->check(changed == 0 && compared > kLeastIdentityValues,
                 text::format("%d values 0 - %.4f shown as their light encoded (c^(1/2.2), within a half's step: %d off)",
                              compared, static_cast<double>(linear_knee), changed));
    gpu.release_surface(target);
}

// --- the metering (added by the low sun's glare) ------------------------------------------------------------------

// A lockable float target filled with one grey (a 16-bit float's bits).
bool fill_grey(render::Gpu& gpu, GpuSurface* target, uint16_t grey)
{
    const std::vector<uint16_t> one(static_cast<std::size_t>(kWidth) * kHeight, grey);
    return fill(gpu, target, one);
}

// The unit's white in cd/m^2 as the meter's shader is given it (a float).
float meter_white_cd()
{
    return static_cast<float>(render::rt::kSolarIlluminance / render::rt::sky_exposure());
}

// (round EX: the histogram) The processor's meter over the inputs' pixels in `rect` (vk::meter_place / meter_weight /
// meter_light / meter_count / meter_window_mean - the meter's twins), the frame pre-exposed by `pre`: the window's mean
// in the unit.
float processor_mean(const std::vector<uint16_t>& values, std::array<uint32_t, 4> rect, float pre = 1.0F)
{
    vk::MeterHistogram histogram;
    const float white = meter_white_cd();
    for (uint32_t j = 0; j < vk::kMeterGrid; ++j) {
        for (uint32_t i = 0; i < vk::kMeterGrid; ++i) {
            const std::array<float, 2> place = vk::meter_place(i, j);
            // (round AE) the sample: its taps' light averaged
            float light = 0.0F;
            for (uint32_t b = 0; b < vk::kMeterTaps; ++b) {
                for (uint32_t a = 0; a < vk::kMeterTaps; ++a) {
                    const std::array<float, 2> tap = vk::meter_tap_place(i, j, a, b);
                    const auto x = core::at(rect, 0) + static_cast<uint32_t>(core::at(tap, 0) * static_cast<float>(core::at(rect, 2)));
                    const auto y = core::at(rect, 1) + static_cast<uint32_t>(core::at(tap, 1) * static_cast<float>(core::at(rect, 3)));
                    const std::array<uint16_t, 3> in = pixel_inputs(values, (static_cast<std::size_t>(y) * kWidth) + x);
                    std::array<float, 3> colour{};
                    for (std::size_t channel = 0; channel < kChannels; ++channel) {
                        const float value = from_half(core::at(in, channel));
                        core::at(colour, channel) = std::isfinite(value) ? value : (value > 0.0F ? 65504.0F : 0.0F);
                    }
                    light += vk::meter_light(colour);
                }
            }
            light /= static_cast<float>(vk::kMeterTaps * vk::kMeterTaps);
            vk::meter_count(&histogram, light / pre * white, vk::meter_weight(place));
        }
    }
    return vk::meter_window_mean(histogram) / white;
}

// One pass of the meter over `target` (filled), its reading and the pixel (0, 0)'s red as mapped.
struct Metered {
    bool ran = false;
    vk::MeterReading reading;
    float shown = 0.0F;
};
Metered meter_pass(render::Gpu& gpu, GpuSurface* target, std::array<uint32_t, 4> rect)
{
    Metered out;
    std::vector<uint8_t> bytes;
    out.ran = run_pass(gpu, target, rect) == 1 && vk::read_surface(target, &bytes) &&
              vk::read_meter(vk::backend(), rect, &out.reading);
    if (out.ran) {
        const std::size_t pixel = (static_cast<std::size_t>(core::at(rect, 1)) * kWidth) + core::at(rect, 0);
        out.shown = from_half(half_at(bytes, {.pixel = pixel, .channel = 0}));
    }
    return out;
}

// The meter (changed by the physical air: one controller, both ways): a view's exposure its log average under the
// calibrated key (at most rt_exposure_adapt stops either way), its mean the processor's, moving toward its target over
// time and starting there after a gap; rt_exposure_adapt=0: no meter.
void check_meter(render::Gpu& gpu, const std::vector<uint16_t>& values, Tally* tally)
{
    text::print("the meter (rt_exposure_adapt):\n");
    constexpr uint16_t kHalfGrey = 0x3800;  // 0.5
    constexpr uint16_t kHalfWhite = 0x3C00; // 1.0
    constexpr float kTolerance = 2.0e-3F;
    const vk::HdrSettings metered{.on = true, .local_exposure = false};
    vk::set_hdr_settings(metered);
    vk::set_hdr_lut({});
    const vk::ToneParameters parameters = vk::tone_parameters(metered);
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr) {
        tally->check(false, "a float target for the meter");
        return;
    }
    const std::array<uint32_t, 4> whole{0, 0, kWidth, kHeight};
    // a white view: down by log2(1 / key) stops, its light x 2^stops (round F: linear light)
    {
        const bool filled = fill_grey(gpu, target, kHalfWhite);
        const Metered white = meter_pass(gpu, target, whole);
        const float mean = vk::meter_light({1.0F, 1.0F, 1.0F});
        const float stops = vk::meter_target_stops(mean, vk::kMeterMostStops, parameters);
        const float factor = std::exp2(stops);
        const std::array<float, 3> mapped = vk::tone_map_reference(parameters, nullptr, {factor, factor, factor});
        const float shown = core::at(mapped, 0);
        tally->check(filled && white.ran && std::abs(white.reading.mean - mean) < kTolerance * mean &&
                         std::abs(white.reading.stops - stops) < kTolerance && std::abs(white.shown - shown) < kStep + kSlack,
                     text::format("a white view (a new viewport: there at once): metered %.4f (the processor's %.4f), "
                                  "%.3f stops (%.3f), factor %.4f, white shown as %.4f (%.4f)",
                                  static_cast<double>(white.reading.mean), static_cast<double>(mean),
                                  static_cast<double>(white.reading.stops), static_cast<double>(stops),
                                  static_cast<double>(white.reading.factor), static_cast<double>(white.shown),
                                  static_cast<double>(shown)));
        // (the readout's luminance) a uniform view: every percentile the white's luminance (the unit's white x its
        // cd/m^2), within half a bin
        const double white_cd = render::rt::kSolarIlluminance / render::rt::sky_exposure();
        const double half_bin = std::exp2(0.5 / vk::kMeterBinsPerStop);
        bool within = white.ran;
        for (std::size_t k = 0; k < 3; ++k) {
            const double got = static_cast<double>(core::at(white.reading.luminance, k));
            within = within && got > white_cd / half_bin && got < white_cd * half_bin;
        }
        // (round L: w the camera's EV100 there - its stops' as the processor makes it)
        const float ev = vk::camera_ev100(white.reading.stops);
        tally->check(within && std::abs(core::at(white.reading.luminance, 3) - ev) < 0.05F,
                     text::format("the readout's luminance of a white view: median %.0f, 95th %.0f, 99.5th %.0f cd/m^2 "
                                  "(white %.0f), the camera at EV100 %.2f",
                                  static_cast<double>(core::at(white.reading.luminance, 0)),
                                  static_cast<double>(core::at(white.reading.luminance, 1)),
                                  static_cast<double>(core::at(white.reading.luminance, 2)), white_cd,
                                  static_cast<double>(core::at(white.reading.luminance, 3))));
    }
    // a mid-grey view (another viewport, its own slot): its stops the processor's, both ways
    const float grey_mean = vk::meter_light({0.5F, 0.5F, 0.5F});
    const float grey_stops = vk::meter_target_stops(grey_mean, vk::kMeterMostStops, parameters);
    {
        const std::array<uint32_t, 4> left_half{0, 0, kWidth / 2, kHeight};
        const bool filled = fill_grey(gpu, target, kHalfGrey);
        const Metered grey = meter_pass(gpu, target, left_half);
        const float factor = std::exp2(grey_stops);
        const std::array<float, 3> mapped =
            vk::tone_map_reference(parameters, nullptr, {0.5F * factor, 0.5F * factor, 0.5F * factor});
        const float shown = core::at(mapped, 0);
        tally->check(filled && grey.ran && std::abs(grey.reading.stops - grey_stops) < kTolerance &&
                         std::abs(grey.shown - shown) < kStep + kSlack,
                     text::format("a mid-grey view (its own viewport): metered %.4f, the key %.3f - %.3f stops (%.3f), "
                                  "grey shown as %.4f (%.4f)",
                                  static_cast<double>(grey.reading.mean), static_cast<double>(vk::meter_key(grey_mean, parameters)),
                                  static_cast<double>(grey.reading.stops), static_cast<double>(grey_stops),
                                  static_cast<double>(grey.shown), static_cast<double>(shown)));
    }
    // the check's random image (to 8 x white, not a number, infinities) on the white view's viewport at once after it:
    // its mean the processor's; on its way from the white's stops toward its target, not there
    {
        const bool filled = fill(gpu, target, values);
        const Metered before = meter_pass(gpu, target, whole);
        const float mean = processor_mean(values, whole);
        const float stops = vk::meter_target_stops(mean, vk::kMeterMostStops, parameters);
        tally->check(filled && before.ran && std::abs(before.reading.mean - mean) < kTolerance * mean &&
                         std::abs(before.reading.target - stops) < kTolerance,
                     text::format("the random image: metered %.4f (the processor's %.4f; the histogram's 10%% - 90%% window), "
                                  "heading for %.3f stops (%.3f)",
                                  static_cast<double>(before.reading.mean), static_cast<double>(mean),
                                  static_cast<double>(before.reading.target),
                                  static_cast<double>(stops)));
        // (a dim image there: brought back up over time - between where it was and its target)
        const bool dimmed = fill_grey(gpu, target, kHalfGrey);
        const Metered moving = meter_pass(gpu, target, whole);
        const bool between = (moving.reading.stops - before.reading.stops) * (grey_stops - moving.reading.stops) > 0.0F;
        tally->check(dimmed && moving.ran && between,
                     text::format("then mid-grey a moment later: there gradually - %.3f stops (from %.3f toward %.3f)",
                                  static_cast<double>(moving.reading.stops), static_cast<double>(before.reading.stops),
                                  static_cast<double>(grey_stops)));
        // (after a gap - a menu over it, a level loading - it starts at its target)
        constexpr auto kGap = std::chrono::milliseconds(600);
        std::this_thread::sleep_for(kGap);
        const bool refilled = fill_grey(gpu, target, kHalfGrey); // (the pass maps the target in place: grey again)
        const Metered later = meter_pass(gpu, target, whole);
        tally->check(refilled && later.ran && std::abs(later.reading.stops - grey_stops) < kTolerance,
                     text::format("after 0.6 s unseen: at its target at once (%.3f stops)",
                                  static_cast<double>(later.reading.stops)));
    }
    // (round S - the eye) 16 x white brought down as far as its key says; a dark view up, under the day's key; the
    // frame's pre-exposure divided out (the physical light metered); below the scotopic floor no further
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const bool filled = fill_grey(gpu, target, kHalfSixteen);
        const Metered bright = meter_pass(gpu, target, whole);
        const float bright_stops = vk::meter_target_stops(kSixteen, vk::kMeterMostStops, parameters);
        tally->check(filled && bright.ran && std::abs(bright.reading.stops - bright_stops) < kTolerance &&
                         std::abs(bright.reading.mean - kSixteen) < kTolerance * kSixteen,
                     text::format("16 x white: metered %.1f (the histogram: no sample clamped), %.3f stops (%.3f)",
                                  static_cast<double>(bright.reading.mean), static_cast<double>(bright.reading.stops),
                                  static_cast<double>(bright_stops)));
        constexpr uint16_t kDark = 0x15BC; // (linear 0.0014)
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const bool dark_filled = fill_grey(gpu, target, kDark);
        const Metered dark = meter_pass(gpu, target, whole);
        const float dark_stops = vk::meter_target_stops(dark.reading.mean, vk::kMeterMostStops, parameters);
        tally->check(dark_filled && dark.ran && std::abs(dark.reading.stops - dark_stops) < kTolerance &&
                         dark.reading.stops > 0.0F && vk::meter_key(dark.reading.mean, parameters) < vk::kMeterKey,
                     text::format("a dark view: metered %.5f, up %.3f stops (%.3f); the key there %.4f (daylight's %.4f)",
                                  static_cast<double>(dark.reading.mean), static_cast<double>(dark.reading.stops),
                                  static_cast<double>(dark_stops), static_cast<double>(vk::meter_key(dark.reading.mean, parameters)),
                                  static_cast<double>(vk::kMeterKey)));
        // the pre-exposure: the same grey under a frame pre-exposed 64 x is metered as 1/64 of it
        constexpr float kPre = 64.0F;
        render::rt::DayLight exposed;
        exposed.on = true;
        exposed.pre_exposure = kPre;
        render::rt::set_day_light(exposed);
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const bool pre_filled = fill_grey(gpu, target, kHalfGrey);
        const Metered pre = meter_pass(gpu, target, whole);
        render::rt::set_day_light({});
        const float pre_stops = vk::meter_target_stops(0.5F / kPre, vk::kMeterMostStops, parameters);
        tally->check(pre_filled && pre.ran && std::abs(pre.reading.mean - (0.5F / kPre)) < kTolerance * 0.5F / kPre &&
                         std::abs(pre.reading.stops - pre_stops) < kTolerance &&
                         std::abs(pre.reading.factor - (std::exp2(pre.reading.stops) / kPre)) <
                             1e-3F * pre.reading.factor,
                     text::format("pre-exposed 64 x: metered %.5f (the light 0.5 / 64), %.3f stops (%.3f), factor %.6f",
                                  static_cast<double>(pre.reading.mean), static_cast<double>(pre.reading.stops),
                                  static_cast<double>(pre_stops), static_cast<double>(pre.reading.factor)));
        // (round S2) the pre-exposure moving with no cut (the clock running): the frame's values x 64 for the same
        // physical light - the eye's state is physical, so the shown picture doesn't jump and nothing is out of range
        {
            constexpr float kSteady = 0.25F;
            constexpr uint16_t kQuarter = 0x3400;         // 0.25
            constexpr uint16_t kQuarterBy64 = 0x4C00;     // 16 = 0.25 x 64
            render::rt::DayLight lit;
            lit.on = true;
            lit.cut = 7;
            lit.pre_exposure = 1.0F;
            render::rt::set_day_light(lit);
            render::rt::note_cut_shown(7);
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            const bool one = fill_grey(gpu, target, kQuarter);
            const Metered at_one = meter_pass(gpu, target, whole);
            lit.pre_exposure = 64.0F;
            render::rt::set_day_light(lit);
            const bool sixty_four = fill_grey(gpu, target, kQuarterBy64);
            const Metered at_64 = meter_pass(gpu, target, whole);
            tally->check(one && sixty_four && at_one.ran && at_64.ran && std::isfinite(at_64.shown) &&
                             std::abs(at_64.shown - at_one.shown) < kTolerance &&
                             std::abs(at_64.reading.stops - at_one.reading.stops) < kTolerance &&
                             std::abs(at_64.reading.mean - kSteady) < kTolerance * kSteady,
                         text::format("the pre-exposure 1 -> 64 with no cut: shown %.4f -> %.4f (no jump, finite), "
                                      "the eye %.3f -> %.3f stops, metered %.4f (the physical light)",
                                      static_cast<double>(at_one.shown), static_cast<double>(at_64.shown),
                                      static_cast<double>(at_one.reading.stops),
                                      static_cast<double>(at_64.reading.stops), static_cast<double>(at_64.reading.mean)));
            // a lighting cut (a time set): the eye starts again at the new view's target - not adapting from the old
            // lighting's state (a night's eye on a dusk was 4 stops over for a second or two); the same change with no
            // cut adapts over time
            lit.pre_exposure = 1.0F;
            render::rt::set_day_light(lit);
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            const bool dark_view = fill_grey(gpu, target, kDark);
            const Metered dark_eye = meter_pass(gpu, target, whole);
            const bool bright_view = fill_grey(gpu, target, kHalfSixteen);
            const Metered no_cut = meter_pass(gpu, target, whole);
            const bool dark_again = fill_grey(gpu, target, kDark);
            const Metered dark_eye_again = meter_pass(gpu, target, whole);
            lit.cut = 8;
            render::rt::set_day_light(lit);
            render::rt::note_cut_shown(8);
            const bool bright_again = fill_grey(gpu, target, kHalfSixteen);
            const Metered cut = meter_pass(gpu, target, whole);
            render::rt::set_day_light({});
            const float bright_target = vk::meter_target_stops(kSixteen, vk::kMeterMostStops, parameters);
            tally->check(dark_view && bright_view && dark_again && bright_again && dark_eye.ran && no_cut.ran &&
                             dark_eye_again.ran && cut.ran && std::abs(cut.reading.stops - bright_target) < kTolerance &&
                             no_cut.reading.stops > bright_target + 1.0F,
                         text::format("a lighting cut from a dark view to a bright one: the eye at its target at once "
                                      "(%.3f stops, the target %.3f); with no cut still adapting (%.3f)",
                                      static_cast<double>(cut.reading.stops), static_cast<double>(bright_target),
                                      static_cast<double>(no_cut.reading.stops)));
            // (round NOBIAS) a camera cut (a teleport, a respawn - frame_blend's, the cut Ray Reconstruction resets on):
            // the eye starts again at the new view's target too, the lighting unchanged
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            const bool dark_once_more = fill_grey(gpu, target, kDark);
            const Metered dark_before_teleport = meter_pass(gpu, target, whole);
            frame_blend::note_cut();
            const bool bright_after_teleport = fill_grey(gpu, target, kHalfSixteen);
            const Metered teleported = meter_pass(gpu, target, whole);
            tally->check(dark_once_more && bright_after_teleport && dark_before_teleport.ran && teleported.ran &&
                             std::abs(teleported.reading.stops - bright_target) < kTolerance,
                         text::format("a camera cut (a teleport) from a dark view to a bright one: the eye at its target "
                                      "at once (%.3f stops, the target %.3f)",
                                      static_cast<double>(teleported.reading.stops), static_cast<double>(bright_target)));
        }
        // (round L - a camera) the key law: night's exposure stays under day's (the view shown darker - round NK: as the
        // curve shows it, linear display light); the exposure
        // within the camera's range - a starless overcast night beyond the least EV100 recorded darker, not brought up;
        // a view brighter than the most EV recorded brighter
        const float day_mean = 0.18F;
        const float night_mean = 0.18F * 2.5e-6F;  // (a full moon's light over the reference day's)
        const float starlit = 0.18F * 2.0e-9F;     // (a moonless, overcast night)
        const std::array<float, 2> range = vk::camera_stops_range();
        const double day_shown = vk::shown_grey(
            parameters, day_mean * std::exp2(vk::meter_target_stops(day_mean, vk::kMeterMostStops, parameters)));
        const double night_shown = vk::shown_grey(
            parameters, night_mean * std::exp2(vk::meter_target_stops(night_mean, vk::kMeterMostStops, parameters)));
        const double starlit_shown = vk::shown_grey(
            parameters, starlit * std::exp2(vk::meter_target_stops(starlit, vk::kMeterMostStops, parameters)));
        const float starlit_ev = vk::camera_ev100(vk::meter_target_stops(starlit, vk::kMeterMostStops, parameters));
        const float glare_ev = vk::camera_ev100(vk::meter_target_stops(1.0e6F, vk::kMeterMostStops, parameters));
        tally->check(night_shown < 0.2 * day_shown && starlit_shown < night_shown &&
                         std::abs(starlit_ev - vk::kCameraLeastEv100) < 1e-3F &&
                         std::abs(glare_ev - vk::kCameraMostEv100) < 1e-3F &&
                         vk::meter_target_stops(starlit, vk::kMeterMostStops, parameters) ==
                             vk::meter_target_stops(starlit * 0.1F, vk::kMeterMostStops, parameters),
                     text::format("the camera: an 18%% day shown %.4f, a full moon's night %.4f (%.1f stops darker), a "
                                  "starless overcast night %.6f at EV100 %.2f (the camera's least %.1f: not brought further "
                                  "up); a glaring view at EV100 %.2f (its most %.1f); stops %.2f - %.2f",
                                  day_shown, night_shown, std::log2(day_shown / night_shown), starlit_shown,
                                  static_cast<double>(starlit_ev), static_cast<double>(vk::kCameraLeastEv100),
                                  static_cast<double>(glare_ev), static_cast<double>(vk::kCameraMostEv100),
                                  static_cast<double>(range[0]), static_cast<double>(range[1])));
        // (round PHOTOMETRY - the dark-adaptation floor) the camera's least EV100 is the exposure the meter gives an 18 %
        // world under the full moon overhead (rt_daylight.h moon_irradiance through the clear air: the sky model's ground
        // light at the zenith) - moonlight, the brightest natural night, shown as the meter's curve shows it; a place
        // lit less (a cistern far from its lamp) not brought up past it
        {
            const render::rt::GroundLight overhead =
                render::rt::ground_light(3.14159265358979 / 2.0, render::rt::aerosol_for(render::rt::Weather::kClear));
            const render::rt::DayRgb moon = render::rt::moon_irradiance(render::rt::kMoonFullAge);
            const double moon_lux = render::rt::kSolarIlluminance *
                                    ((0.2126 * moon[0]) + (0.7152 * moon[1]) + (0.0722 * moon[2])) *
                                    (overhead.direct + overhead.sky);
            const auto moonlit = static_cast<float>(0.18 * moon_lux / render::rt::unit_illuminance());
            const float floor_ev = vk::camera_ev100(std::log2(vk::meter_key(moonlit, parameters) / moonlit));
            const float moonlit_ev = vk::camera_ev100(vk::meter_target_stops(moonlit, vk::kMeterMostStops, parameters));
            const float darker_ev = vk::camera_ev100(vk::meter_target_stops(moonlit * 0.1F, vk::kMeterMostStops, parameters));
            // (round ADAPT) the curve and the floor are one formula: stops(L) = log2(key(L') / L'), L' = max(L, the
            // moonlit world) - over 1e-6 x to 1e7 x the moonlit world (below the camera's most)
            float worst_formula = 0.0F;
            for (float mean = moonlit * 1.0e-6F; mean < moonlit * 1.0e7F; mean *= 1.5F) {
                const float at = std::max(mean, moonlit);
                const float formula = std::log2(vk::meter_key(at, parameters) / at);
                worst_formula = std::max(
                    worst_formula, std::abs(vk::meter_target_stops(mean, vk::kMeterMostStops, parameters) - formula));
            }
            text::print("  one formula with the floor: at most %.3f stops off\n", static_cast<double>(worst_formula));
            tally->check(std::abs(floor_ev - vk::kCameraLeastEv100) < 0.05F && std::abs(moonlit_ev - floor_ev) < 0.05F &&
                             std::abs(darker_ev - floor_ev) < 0.05F && moon_lux > 0.15 && moon_lux < 0.4 &&
                             worst_formula < 0.05F,
                         text::format("the camera's least EV100 %.2f: the full moon overhead lights the ground with %.3f lux "
                                      "(an 18%% world %.4f cd/m^2), exposed at EV100 %.2f; a place lit 10 x less no "
                                      "further up (EV100 %.2f)",
                                      static_cast<double>(vk::kCameraLeastEv100), moon_lux,
                                      static_cast<double>(moonlit) * render::rt::unit_illuminance() / 3.14159265358979,
                                      static_cast<double>(floor_ev), static_cast<double>(darker_ev)));
        }
        // every exposure the meter picks is within the camera's EV range
        bool in_range = true;
        for (float mean = 1.0e-12F; mean < 1.0e7F; mean *= 3.0F) {
            const float ev = vk::camera_ev100(vk::meter_target_stops(mean, vk::kMeterMostStops, parameters));
            in_range = in_range && ev >= vk::kCameraLeastEv100 - 1e-3F && ev <= vk::kCameraMostEv100 + 1e-3F;
        }
        tally->check(in_range, "the exposure within the camera's EV100 range at every metered light (1e-12 - 1e7)");
    }
    // (round L - a camera, not an eye) night keeps its colour: a red surface at 0.01 cd/m^2, exposed as the camera
    // exposes a night of it, stays red after the tone pass (no rod vision: no greying, no blue)
    {
        const vk::ToneParameters camera = vk::tone_parameters(metered);
        const auto unit_cd = static_cast<float>(render::rt::unit_illuminance() / 3.14159265);
        const float y = 0.01F / unit_cd; // (0.01 cd/m^2 in the unit)
        const float k = y / ((6.0F * 0.2126F) + 0.7152F + 0.0722F); // (a red of luminance y: 6 : 1 : 1)
        const std::array<float, 3> red{6.0F * k, k, k};
        vk::ToneParameters exposed = camera;
        exposed.scale = camera.scale * std::exp2(vk::meter_target_stops(y, vk::kMeterMostStops, parameters));
        const std::array<float, 3> shown = vk::tone_map_reference(exposed, nullptr, red);
        const std::array<float, 3> day = vk::tone_map_reference(camera, nullptr, {0.6F, 0.1F, 0.1F});
        tally->check(shown[0] > 2.0F * shown[1] && shown[0] > 2.0F * shown[2] && std::abs(shown[1] - shown[2]) < 0.02F &&
                         day[0] > 2.0F * day[1],
                     text::format("a red surface at 0.01 cd/m^2 stays red after the tone pass: %.3f %.3f %.3f (by day "
                                  "%.3f %.3f %.3f)",
                                  static_cast<double>(shown[0]), static_cast<double>(shown[1]),
                                  static_cast<double>(shown[2]), static_cast<double>(day[0]), static_cast<double>(day[1]),
                                  static_cast<double>(day[2])));
    }
    // off: no meter - white shown as the curve alone
    {
        vk::HdrSettings off = metered;
        off.exposure_adapt = 0.0F;
        vk::set_hdr_settings(off);
        const bool filled = fill_grey(gpu, target, kHalfWhite);
        std::vector<uint8_t> bytes;
        const bool ran = filled && run_pass(gpu, target, whole) == 1 && vk::read_surface(target, &bytes);
        const float shown = ran ? from_half(half_at(bytes, {.pixel = 0, .channel = 0})) : 0.0F;
        const std::array<float, 3> mapped = vk::tone_map_reference(vk::tone_parameters(off), nullptr, {1.0F, 1.0F, 1.0F});
        const float wanted = core::at(mapped, 0);
        tally->check(ran && std::abs(shown - wanted) < kStep + kSlack,
                     text::format("rt_exposure_adapt=0: white shown as the curve alone (%.4f, %.4f)",
                                  static_cast<double>(shown), static_cast<double>(wanted)));
    }
    gpu.release_surface(target);
}

// --- (round EX) the camera: the histogram's auto exposure, the local exposure, ACES --------------------------------

// A float as the nearest 16-bit float (the check's pictures: 0 for not above 0, the largest for beyond it).
uint16_t to_half(float value)
{
    constexpr int kBias = 15;
    constexpr uint32_t kMantissaBits = 10;
    constexpr float kMantissaOne = 1024.0F;
    constexpr uint32_t kMantissaCarry = 1024U;
    constexpr int kDenormalPower = 24;
    constexpr int kTopExponent = 31;
    constexpr uint16_t kLargestHalf = 0x7BFF;
    if (!(value > 0.0F)) {
        return 0;
    }
    int exponent = 0;
    const float fraction = std::frexp(value, &exponent); // (value = fraction x 2^exponent, fraction 0.5 - 1)
    int biased = exponent - 1 + kBias;
    if (biased <= 0) {
        return static_cast<uint16_t>(std::lround(std::ldexp(value, kDenormalPower)));
    }
    auto mantissa = static_cast<uint32_t>(std::lround(((fraction * 2.0F) - 1.0F) * kMantissaOne));
    if (mantissa == kMantissaCarry) {
        mantissa = 0;
        ++biased;
    }
    if (biased >= kTopExponent) {
        return kLargestHalf;
    }
    return static_cast<uint16_t>((static_cast<uint32_t>(biased) << kMantissaBits) | mantissa);
}

// A grey picture (one linear value a pixel, row by row) made of 16-bit floats: the values as the target holds them.
std::vector<float> grey_picture(const std::vector<float>& wanted)
{
    std::vector<float> made(wanted.size());
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        core::at(made, i) = from_half(to_half(core::at(wanted, i)));
    }
    return made;
}

bool fill_picture(render::Gpu& gpu, GpuSurface* target, const std::vector<float>& grey)
{
    render::GpuLockedRect locked{};
    if (gpu.lock_surface(target, &locked, nullptr, 0) != value::kResultOk) {
        return false;
    }
    const std::span<uint8_t> bytes(static_cast<uint8_t*>(locked.bits), static_cast<std::size_t>(kWidth) * kHeight * kHalfPixelBytes);
    for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kWidth) * kHeight; ++pixel) {
        const uint16_t bits = to_half(core::at(grey, pixel));
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            put_half(bytes, {.pixel = pixel, .channel = channel}, bits);
        }
        put_half(bytes, {.pixel = pixel, .channel = 3}, kHalfAlpha);
    }
    return gpu.unlock_surface(target) == value::kResultOk;
}

// The processor's meter over a grey picture pre-exposed by `pre` (the whole target): the window's mean in the unit.
float picture_mean(const std::vector<float>& grey, float pre)
{
    vk::MeterHistogram histogram;
    const float white = meter_white_cd();
    for (uint32_t j = 0; j < vk::kMeterGrid; ++j) {
        for (uint32_t i = 0; i < vk::kMeterGrid; ++i) {
            const std::array<float, 2> place = vk::meter_place(i, j);
            float light = 0.0F; // (round AE: the sample's taps averaged)
            for (uint32_t b = 0; b < vk::kMeterTaps; ++b) {
                for (uint32_t a = 0; a < vk::kMeterTaps; ++a) {
                    const std::array<float, 2> tap = vk::meter_tap_place(i, j, a, b);
                    const auto x = static_cast<uint32_t>(core::at(tap, 0) * static_cast<float>(kWidth));
                    const auto y = static_cast<uint32_t>(core::at(tap, 1) * static_cast<float>(kHeight));
                    const float g = core::at(grey, (static_cast<std::size_t>(y) * kWidth) + x);
                    light += vk::meter_light({g, g, g});
                }
            }
            light /= static_cast<float>(vk::kMeterTaps * vk::kMeterTaps);
            vk::meter_count(&histogram, light / pre * white, vk::meter_weight(place));
        }
    }
    return vk::meter_window_mean(histogram) / white;
}

// The pass's picture (each pixel's red as mapped) after a run over the whole target; empty when it failed.
std::vector<float> shown_picture(render::Gpu& gpu, GpuSurface* target)
{
    std::vector<float> shown;
    std::vector<uint8_t> bytes;
    if (run_pass(gpu, target, {0, 0, kWidth, kHeight}) != 1 || !vk::read_surface(target, &bytes)) {
        return shown;
    }
    shown.resize(static_cast<std::size_t>(kWidth) * kHeight);
    for (std::size_t pixel = 0; pixel < shown.size(); ++pixel) {
        core::at(shown, pixel) = from_half(half_at(bytes, {.pixel = pixel, .channel = 0}));
    }
    return shown;
}

// The pass's picture against the processor's (the exposure's factor, the local exposure's twin about `pivot` - or none -
// and the curve): how many pixels are more than two steps off, and the largest difference.
struct Agreement {
    int off = 0;
    float worst = 0.0F;
    std::vector<float> local; // (the twin's factors)
    std::vector<float> wanted;
};
Agreement compare_picture(const std::vector<float>& grey, const std::vector<float>& shown, float factor, float pivot,
                          bool local, const vk::ToneParameters& tone)
{
    Agreement out;
    std::vector<float> exposed(grey.size());
    for (std::size_t i = 0; i < grey.size(); ++i) {
        const float g = core::at(grey, i);
        core::at(exposed, i) = vk::meter_light({g, g, g}) * factor;
    }
    out.local = local ? vk::local_exposure_reference(kWidth, kHeight, exposed, pivot)
                      : std::vector<float>(grey.size(), 1.0F);
    out.wanted.resize(grey.size());
    for (std::size_t i = 0; i < grey.size(); ++i) {
        const float c = core::at(grey, i) * factor * core::at(out.local, i);
        const std::array<float, 3> mapped = vk::tone_map_reference(tone, nullptr, {c, c, c});
        core::at(out.wanted, i) = core::at(mapped, 0);
        if (i < shown.size()) {
            const float error = std::abs(core::at(shown, i) - core::at(out.wanted, i));
            out.worst = std::max(out.worst, error);
            out.off += error > (2.0F * kStep) + kSlack ? 1 : 0;
        }
    }
    return out;
}

// A shown value at white: what would be written as 255.
constexpr float kClipped = 254.5F / 255.0F;

// (round AE) What stands in for an upscaler / denoiser that loses light (rt::ViewOrder::kUpscale): the view's target
// cleared darker after the world is drawn.
class DarkeningListener final : public render::rt::ViewListener {
public:
    explicit DarkeningListener(render::Gpu* gpu) : gpu_(gpu) {}
    [[nodiscard]] int order() const override { return render::rt::ViewOrder::kUpscale; }
    void opaque_drawn(const render::rt::ViewDrawn& /*view*/) override {}
    void world_drawn(const render::rt::ViewDrawn& /*view*/) override
    {
        constexpr uint32_t kDarkGrey = 0xFF101010U;
        gpu_->clear(0, nullptr, value::kClearTarget, kDarkGrey, 1.0F, 0);
    }

private:
    render::Gpu* gpu_;
};

// (round AE) The meter reads the scene's light as drawn - before the upscaler / denoiser (rt::ViewOrder::kMeter), so a
// denoiser losing light can't move the exposure; and on a still view whose frame is pre-exposed by the camera's own
// exposure each frame (rt_daylight.h pre_exposure_for - the loop the game runs), the reading stays where it is.
void check_meter_source(render::Gpu& gpu, Tally* tally)
{
    text::print("the meter's source (round AE):\n");
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr) {
        tally->check(false, "a float target for the meter's source");
        return;
    }
    vk::set_hdr_lut({});
    const std::array<uint32_t, 4> whole{0, 0, kWidth, kHeight};
    constexpr float kTolerance = 2.0e-3F;
    constexpr auto kGap = std::chrono::milliseconds(600);
    render::rt::set_day_light({});
    vk::set_hdr_settings({.on = true, .local_exposure = false});
    // 1. a mid-grey view, the "upscaler" after it darkening the target: metered as drawn
    {
        std::this_thread::sleep_for(kGap);
        DarkeningListener darkening(&gpu);
        render::rt::add_view_listener(&darkening);
        constexpr uint16_t kHalfGrey = 0x3800; // 0.5
        const bool filled = fill_grey(gpu, target, kHalfGrey);
        const Metered grey = meter_pass(gpu, target, whole);
        render::rt::remove_view_listener(&darkening);
        const float mean = vk::meter_light({0.5F, 0.5F, 0.5F});
        tally->check(filled && grey.ran && std::abs(grey.reading.mean - mean) < kTolerance * mean,
                     text::format("metered before the upscaler: a mid-grey view darkened after it (at kUpscale) is "
                                  "metered %.4f (drawn: %.4f)",
                                  static_cast<double>(grey.reading.mean), static_cast<double>(mean)));
    }
    // 1b. a path tracer's one sample a pixel (the denoiser's input): each pixel 0.18 x an exponential draw of mean 1 -
    // metered as its light (a pixel's log averages 0.83 stops under it; the samples' taps are averaged first)
    {
        std::this_thread::sleep_for(kGap);
        const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
        std::vector<float> noisy(pixels);
        uint32_t seed = 4242U;
        for (float& value : noisy) {
            seed = (seed * 1664525U) + 1013904223U;
            const double unit = (static_cast<double>(seed >> 8U) + 0.5) / 16777216.0;
            value = static_cast<float>(-std::log(unit) * 0.18);
        }
        const std::vector<float> grey = grey_picture(noisy);
        const bool filled = fill_picture(gpu, target, grey);
        const Metered metered = meter_pass(gpu, target, whole);
        const float twin = picture_mean(grey, 1.0F);
        const float light = vk::meter_light({0.18F, 0.18F, 0.18F});
        tally->check(filled && metered.ran && std::abs(metered.reading.mean - twin) < kTolerance * twin &&
                         std::abs(std::log2(metered.reading.mean / light)) < 0.1F,
                     text::format("one noisy sample a pixel (exponential, mean %.3f): metered %.4f (the processor's %.4f), "
                                  "%+.3f stops from the light",
                                  static_cast<double>(light), static_cast<double>(metered.reading.mean),
                                  static_cast<double>(twin), static_cast<double>(std::log2(metered.reading.mean / light))));
    }
    // 2. a still night street with lamp-lit patches, the frame pre-exposed every pass by the camera's exposure read back
    // from the meter (the game's loop): the reading and the camera steady
    {
        const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
        constexpr float kStreet = 0.005F; // cd/m^2
        constexpr float kLamplit = 24.0F;
        constexpr uint32_t kPatch = 40;
        const float white = meter_white_cd();
        std::vector<float> physical(pixels);
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                const bool patch = (x >= 16 && x < 16 + kPatch && y >= 16 && y < 16 + kPatch) ||
                                   (x >= 200 && x < 200 + kPatch && y >= 72 && y < 72 + kPatch);
                core::at(physical, (static_cast<std::size_t>(y) * kWidth) + x) = (patch ? kLamplit : kStreet) / white;
            }
        }
        render::rt::DayLight night;
        night.on = true;
        constexpr uint64_t kCut = 21;
        night.cut = kCut;
        render::rt::set_camera_exposure(65536.0F); // (a camera already near the street's exposure: the steady state looked at)
        render::rt::set_day_light(night);
        render::rt::note_cut_shown(kCut);
        std::this_thread::sleep_for(kGap);
        constexpr int kPasses = 150;
        constexpr int kSettled = 30; // (the camera read back and followed by then)
        constexpr auto kFrame = std::chrono::milliseconds(8);
        float least = std::numeric_limits<float>::max();
        float most = 0.0F;
        float least_stops = std::numeric_limits<float>::max();
        float most_stops = -std::numeric_limits<float>::max();
        float last_pre = 0.0F;
        float last_factor = 0.0F;
        bool ran = true;
        for (int pass = 0; pass < kPasses && ran; ++pass) {
            night.pre_exposure = render::rt::pre_exposure_for(night);
            render::rt::set_day_light(night);
            std::vector<float> wanted(pixels);
            for (std::size_t i = 0; i < pixels; ++i) {
                core::at(wanted, i) = core::at(physical, i) * night.pre_exposure;
            }
            ran = fill_picture(gpu, target, grey_picture(wanted));
            const Metered metered = meter_pass(gpu, target, whole);
            ran = ran && metered.ran;
            if (pass >= kSettled) {
                least = std::min(least, metered.reading.mean);
                most = std::max(most, metered.reading.mean);
                least_stops = std::min(least_stops, metered.reading.stops);
                most_stops = std::max(most_stops, metered.reading.stops);
            }
            last_pre = night.pre_exposure;
            last_factor = metered.reading.factor;
            std::this_thread::sleep_for(kFrame);
        }
        render::rt::set_day_light({});
        render::rt::set_camera_exposure(0.0F);
        const float camera = std::exp2(0.5F * (least_stops + most_stops));
        tally->check(ran && most > 0.0F && (most - least) < 0.005F * most && (most_stops - least_stops) < 0.01F &&
                         std::abs(last_pre / camera - 1.0F) < 0.01F && std::abs(last_factor * last_pre / camera - 1.0F) < 0.01F,
                     text::format("a still night street pre-exposed by the camera each pass (%d passes): metered %.4g - "
                                  "%.4g cd/m^2, the camera %.3f - %.3f stops; the pre-exposure %.5g = the camera's %.5g, "
                                  "the factor on the frame %.4f",
                                  kPasses - kSettled, static_cast<double>(least * white), static_cast<double>(most * white),
                                  static_cast<double>(least_stops), static_cast<double>(most_stops),
                                  static_cast<double>(last_pre), static_cast<double>(camera),
                                  static_cast<double>(last_factor * last_pre / camera)));
    }
    // 3. the camera set by hand: the frame's pre-exposure is its exposure (not the daylight's rule)
    {
        constexpr float kEv = 2.0F;
        vk::set_manual_ev100(true, kEv);
        render::rt::DayLight night;
        night.on = true;
        night.illuminance_lux = 0.1F;
        render::rt::set_day_light(night);
        const bool ran = run_pass(gpu, target, whole) == 1;
        const float pre = render::rt::pre_exposure_for(night);
        vk::set_manual_ev100(false, 0.0F);
        render::rt::set_day_light({});
        render::rt::set_camera_exposure(0.0F);
        const float wanted = vk::exposure_at_ev100(kEv);
        tally->check(ran && std::abs(pre / wanted - 1.0F) < 1e-4F,
                     text::format("the camera set by hand (EV100 %.1f): the frame's pre-exposure %.6g = its exposure %.6g",
                                  static_cast<double>(kEv), static_cast<double>(pre), static_cast<double>(wanted)));
    }
    gpu.release_surface(target);
}

// (round LS2) A covered pass (a level's first frames under the loading screen - engine/gfx/level_cover.h): the view
// metered, then - as the frame's end asks it, before the frame is ended - whether the exposure is settled.
struct CoveredPass {
    bool ran = false;
    bool settled = false;
};
CoveredPass covered_pass(render::Gpu& gpu, GpuSurface* target, std::array<uint32_t, 4> rect)
{
    CoveredPass out;
    gpu.begin_scene();
    gpu.set_render_target(0, target);
    gpu.set_depth_surface(nullptr);
    const uint64_t before = vk::tone_map_passes();
    render::rt::world_view_drawn(view_of(rect));
    out.ran = vk::tone_map_passes() - before == 1;
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        out.settled = vk::exposure_settled(state);
    }
    gpu.end_scene();
    out.ran = out.ran && gpu.present() == value::kResultOk; // (the frame ended: its readout becomes the finished frame's)
    std::vector<uint8_t> bytes;
    out.ran = out.ran && vk::read_surface(target, &bytes);
    return out;
}

// (round LS2) The camera's exposure settled under the cover: the rule's cases, then a still night street whose first
// frame is pre-exposed far from its camera (no reading yet: the light on the ground's rule), the frame pre-exposed every
// pass by the camera read back (rt::latch_pre_exposure - the game's render-only frames): settled within the cover, the
// eye then at its target, and no ramp after the reveal (the passes after it adapt by their time, from there).
void check_cover_exposure(render::Gpu& gpu, Tally* tally)
{
    text::print("the camera's exposure under the loading screen (round LS2):\n");
    {
        const vk::SettleReading at{.stops = 3.0F, .target = 3.02F, .metered_with = std::exp2(3.05F), .pre_follows = true,
                                   .last_known = true, .last_target = 3.0F};
        vk::SettleReading off = at;
        off.metered_with = 1.0F;
        vk::SettleReading unfollowed = off;
        unfollowed.pre_follows = false;
        constexpr float kHalfStop = 0.5F;
        constexpr float kStop = 1.0F;
        vk::SettleReading moving = at;
        moving.last_target = at.target - kHalfStop;
        vk::SettleReading first = at;
        first.last_known = false;
        vk::SettleReading adapting = at;
        adapting.stops = at.stops - kStop;
        tally->check(vk::settled_reading(at) && !vk::settled_reading(off) && vk::settled_reading(unfollowed) &&
                         !vk::settled_reading(moving) && !vk::settled_reading(first) && !vk::settled_reading(adapting),
                     "the settled rule: the camera at its target, the frame exposed there (when the pre-exposure follows "
                     "it), the target steady - each within a tenth of a stop");
    }
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr) {
        tally->check(false, "a float target for the cover's meter");
        return;
    }
    vk::set_hdr_lut({});
    vk::set_hdr_settings({.on = true, .local_exposure = false});
    const std::array<uint32_t, 4> whole{0, 0, kWidth, kHeight};
    const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
    constexpr float kStreet = 0.005F; // cd/m^2
    constexpr float kLamplit = 24.0F;
    constexpr uint32_t kPatch = 40;
    const float white = meter_white_cd();
    std::vector<float> physical(pixels);
    for (uint32_t y = 0; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            const bool patch = x >= 16 && x < 16 + kPatch && y >= 16 && y < 16 + kPatch;
            core::at(physical, (static_cast<std::size_t>(y) * kWidth) + x) = (patch ? kLamplit : kStreet) / white;
        }
    }
    render::rt::DayLight night;
    night.on = true;
    constexpr float kDayLux = 2.0e4F; // (the ground's rule for the first frame: a day's - far from the street's camera)
    night.illuminance_lux = kDayLux;
    constexpr uint64_t kCut = 31;
    night.cut = kCut;
    render::rt::set_camera_exposure(0.0F);
    night.pre_exposure = render::rt::pre_exposure_for(night);
    render::rt::set_day_light(night);
    render::rt::note_cut_shown(kCut);
    constexpr auto kGap = std::chrono::milliseconds(600); // (past the meter's longest gap: a slot starts again)
    std::this_thread::sleep_for(kGap);
    constexpr auto kFrame = std::chrono::milliseconds(8);
    constexpr int kMostPasses = 120; // (about a second of frames: the cover's guard is ten)
    render::level_cover::set_covered(true);
    const auto pass_at = [&]() {
        render::rt::latch_pre_exposure(); // (the render-only frame's latch)
        const float pre = render::rt::frame_pre_exposure();
        std::vector<float> wanted(pixels);
        for (std::size_t i = 0; i < pixels; ++i) {
            core::at(wanted, i) = core::at(physical, i) * pre;
        }
        const bool filled = fill_picture(gpu, target, grey_picture(wanted));
        return filled;
    };
    const float first_pre = render::rt::frame_pre_exposure();
    int settled_at = -1;
    bool ran = true;
    for (int pass = 0; pass < kMostPasses && ran && settled_at < 0; ++pass) {
        const bool filled = pass_at();
        const CoveredPass covered = covered_pass(gpu, target, whole);
        ran = filled && covered.ran;
        if (covered.settled) {
            settled_at = pass;
        }
        std::this_thread::sleep_for(kFrame);
    }
    vk::MeterReading reveal;
    const bool read = vk::read_meter(vk::backend(), whole, &reveal);
    render::level_cover::set_covered(false);
    // the frames shown after it: the eye adapting by their time - from its target, so it stays there
    float least = std::numeric_limits<float>::max();
    float most = -std::numeric_limits<float>::max();
    constexpr int kShown = 40;
    for (int pass = 0; pass < kShown && ran; ++pass) {
        const bool filled = pass_at();
        const Metered shown = meter_pass(gpu, target, whole);
        ran = filled && shown.ran;
        least = std::min(least, shown.reading.stops);
        most = std::max(most, shown.reading.stops);
        std::this_thread::sleep_for(kFrame);
    }
    const float last_pre = render::rt::pre_exposure_for(night);
    render::rt::set_day_light({});
    render::rt::set_camera_exposure(0.0F);
    constexpr float kFarOff = 2.0F; // (stops: the first frame's pre-exposure far from the camera it settles at)
    tally->check(ran && read && settled_at >= 0 && std::abs(reveal.stops - reveal.target) <= vk::kSettledStops &&
                     std::abs(std::log2(first_pre) - reveal.stops) > kFarOff,
                 text::format("a still night street under the cover: the first frame pre-exposed x %.4g (%+.2f stops "
                              "from the camera it settles at), settled at the covered pass %d; the camera %+.3f stops, "
                              "its target %+.3f",
                              static_cast<double>(first_pre),
                              static_cast<double>(std::log2(first_pre) - reveal.stops), settled_at,
                              static_cast<double>(reveal.stops), static_cast<double>(reveal.target)));
    tally->check(ran && read && most - least <= vk::kSettledStops && std::abs(least - reveal.stops) <= vk::kSettledStops &&
                     std::abs(most - reveal.stops) <= vk::kSettledStops,
                 text::format("after the reveal (%d frames): the camera %+.3f - %+.3f stops (at the reveal %+.3f) - no "
                              "ramp; the pre-exposure %.5g",
                              kShown, static_cast<double>(least), static_cast<double>(most),
                              static_cast<double>(reveal.stops), static_cast<double>(last_pre)));
    gpu.release_surface(target);
}

void check_camera(render::Gpu& gpu, Tally* tally)
{
    text::print("the camera (round EX: histogram auto exposure, local exposure, ACES):\n");
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr) {
        tally->check(false, "a float target for the camera");
        return;
    }
    vk::set_hdr_lut({});
    const std::array<uint32_t, 4> whole{0, 0, kWidth, kHeight};
    const vk::ToneParameters aces = vk::tone_parameters({.on = true});
    const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
    const auto at = [](uint32_t x, uint32_t y) { return (static_cast<std::size_t>(y) * kWidth) + x; };
    constexpr float kTolerance = 2.0e-3F;
    constexpr auto kGap = std::chrono::milliseconds(600);
    tally->check(aces.curve == 2, "the default tone curve: ACES (rt_tonemap 2)");
    // 1. a uniform view at the reference day's average: metered to middle grey, shown as ACES shows 0.18
    {
        vk::set_hdr_settings({.on = true, .local_exposure = false});
        std::this_thread::sleep_for(kGap);
        const std::vector<float> grey = grey_picture(std::vector<float>(pixels, vk::kMeterKey));
        const bool filled = fill_picture(gpu, target, grey);
        const Metered day = meter_pass(gpu, target, whole);
        const float exposed = grey.front() * day.reading.factor;
        const std::array<float, 3> mapped = vk::tone_map_reference(aces, nullptr, {exposed, exposed, exposed});
        const float wanted = core::at(mapped, 0);
        tally->check(filled && day.ran && std::abs(day.reading.key - vk::kMeterKey) < 1e-3F &&
                         std::abs(exposed - vk::kMeterKey) < kTolerance * vk::kMeterKey &&
                         std::abs(day.shown - wanted) < kStep + kSlack,
                     text::format("a uniform day-grey view: key %.4f (middle grey %.2f), exposed to %.4f, shown %.4f "
                                  "(%.0f of 255; ACES's %.4f)",
                                  static_cast<double>(day.reading.key), static_cast<double>(vk::kMeterKey),
                                  static_cast<double>(exposed), static_cast<double>(day.shown),
                                  static_cast<double>(day.shown * kByteSteps), static_cast<double>(wanted)));
    }
    // 2. a night street (0.005 cd/m^2) with two lamp-lit patches (2.56 cd/m^2, 9 stops up - round NK: was 24, 12 stops,
    // with the key before, ~2.4 stops darker at this street; the user's Boston spot's 99.5th percentile is 2.2 cd/m^2
    // over a 0.11 street; 40 x 40 pixels, under a tenth of the view): the histogram's window leaves the patches out of
    // the average (the street is exposed for); with the local exposure and ACES the patches stay below white and keep
    // their detail - without, they clip
    constexpr float kPre = 65536.0F;
    constexpr float kStreet = 0.005F; // cd/m^2
    constexpr float kLamplit = 2.56F;
    constexpr uint32_t kPatch = 40;
    const std::array<std::array<uint32_t, 2>, 2> patches{{{16, 16}, {200, 72}}};
    const auto in_patch = [&patches](uint32_t x, uint32_t y) {
        return std::ranges::any_of(patches, [x, y](const std::array<uint32_t, 2>& p) {
            return x >= p[0] && x < p[0] + kPatch && y >= p[1] && y < p[1] + kPatch;
        });
    };
    render::rt::DayLight night;
    night.on = true;
    night.pre_exposure = kPre;
    constexpr uint64_t kNightCut = 9;
    night.cut = kNightCut;
    {
        render::rt::set_day_light(night);
        render::rt::note_cut_shown(kNightCut); // (the cut's light shown: the meter adapts, not settling)
        vk::set_hdr_settings({.on = true});
        std::this_thread::sleep_for(kGap);
        const float white = meter_white_cd();
        std::vector<float> wanted(pixels);
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                core::at(wanted, at(x, y)) = (in_patch(x, y) ? kLamplit : kStreet) / white * kPre;
            }
        }
        const std::vector<float> grey = grey_picture(wanted);
        const bool filled = fill_picture(gpu, target, grey);
        const std::vector<float> shown = shown_picture(gpu, target);
        vk::MeterReading reading;
        const bool read = vk::read_meter(vk::backend(), whole, &reading);
        const float mean = picture_mean(grey, kPre);
        const float street = grey.back() / kPre;
        tally->check(filled && read && !shown.empty() && std::abs(reading.mean - mean) < kTolerance * mean &&
                         std::abs(mean - street) < 0.01F * street,
                     text::format("a night street with lamp-lit patches: metered %.4g cd/m^2 (the processor's %.4g; "
                                  "the street %.4g - the patches outside the window), key %.4f, EV100 %.2f",
                                  static_cast<double>(reading.mean * white), static_cast<double>(mean * white),
                                  static_cast<double>(street * white), static_cast<double>(reading.key),
                                  static_cast<double>(core::at(reading.luminance, 3))));
        const Agreement with = compare_picture(grey, shown, reading.factor, reading.key, true, aces);
        const Agreement without = compare_picture(grey, shown, reading.factor, reading.key, false, aces);
        tally->check(with.off == 0, text::format("the pass's picture the processor's (the local exposure's twin): %d "
                                                 "pixels over two steps off, the largest %.2f steps",
                                                 with.off, static_cast<double>(with.worst * kByteSteps)));
        int lit = 0;
        int clipped = 0;
        int clipped_without = 0;
        float dimmest_without = 1.0F; // (round NK: the patches without the local exposure - nearer white)
        float brightest = 0.0F;
        float dimmest = 1.0F;
        float street_shown = 0.0F;
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                const float value = core::at(shown, at(x, y));
                if (!in_patch(x, y)) {
                    street_shown = std::max(street_shown, value);
                    continue;
                }
                ++lit;
                clipped += value >= kClipped ? 1 : 0;
                clipped_without += core::at(without.wanted, at(x, y)) >= kClipped ? 1 : 0;
                dimmest_without = std::min(dimmest_without, core::at(without.wanted, at(x, y)));
                brightest = std::max(brightest, value);
                dimmest = std::min(dimmest, value);
            }
        }
        tally->check(lit > 0 && clipped == 0 && dimmest_without > brightest && street_shown > 0.0F &&
                         street_shown < dimmest,
                     text::format("the patches below white with the local exposure (%d of %d at white; shown %.0f - "
                                  "%.0f of 255), nearer white without it (from %.1f; %d at white); the street shown %.0f",
                                  clipped, lit, static_cast<double>(dimmest * kByteSteps),
                                  static_cast<double>(brightest * kByteSteps),
                                  static_cast<double>(dimmest_without * kByteSteps), clipped_without,
                                  static_cast<double>(street_shown * kByteSteps)));
        // 3. adaptation: from the night to a day-grey view with no gap - each pass's stops toward the target, never
        // past it, the distance shrinking (no overshoot, no oscillation)
        const std::vector<float> day = grey_picture(std::vector<float>(pixels, vk::kMeterKey * kPre * 0.01F));
        bool steady = fill_picture(gpu, target, day);
        float last_distance = 0.0F;
        float first_target = 0.0F;
        constexpr int kSteps = 10;
        std::string path;
        for (int step = 0; step < kSteps && steady; ++step) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            steady = fill_picture(gpu, target, day);
            const Metered moving = meter_pass(gpu, target, whole);
            steady = steady && moving.ran;
            const float distance = moving.reading.target - moving.reading.stops;
            if (step == 0) {
                first_target = moving.reading.target;
            } else {
                steady = steady && std::abs(moving.reading.target - first_target) < kTolerance &&
                         distance * last_distance > 0.0F && std::abs(distance) < std::abs(last_distance);
            }
            last_distance = distance;
            path += text::format(" %.2f", static_cast<double>(moving.reading.stops));
        }
        tally->check(steady, text::format("adapting night -> day: stops%s toward %.2f - monotonic, never past it",
                                          path.c_str(), static_cast<double>(first_target)));
        render::rt::set_day_light({});
    }
    // 4. the local exposure about the fixed key (rt_exposure_adapt=0: the light x 1): a uniform view at the key left as
    // it is; two halves 4 stops either side of it keep their log mean; an 8-stop edge not crossed by the grid - each
    // side's factor within the blurred luminance's share of the contrast (0.6 x 0.2 x 8 stops), the edge's step kept
    {
        vk::set_hdr_settings({.on = true, .exposure_adapt = 0.0F});
        const vk::ToneParameters fixed = vk::tone_parameters({.on = true, .exposure_adapt = 0.0F});
        const std::vector<float> uniform = grey_picture(std::vector<float>(pixels, vk::kMeterKey));
        const bool filled = fill_picture(gpu, target, uniform);
        const std::vector<float> shown = shown_picture(gpu, target);
        const Agreement same = compare_picture(uniform, shown, 1.0F, vk::kMeterKey, true, fixed);
        float most = 0.0F;
        for (const float factor : same.local) {
            most = std::max(most, std::abs(std::log2(factor)));
        }
        tally->check(filled && !shown.empty() && same.off == 0 && most < 1e-3F,
                     text::format("a uniform view at the key: the local exposure's factor 1 (at most %.5f stops off), "
                                  "the pass the processor's (%d off)",
                                  static_cast<double>(most), same.off));
        constexpr float kSpread = 16.0F; // (4 stops)
        const auto halves = [&](uint32_t edge) {
            std::vector<float> wanted(pixels);
            for (uint32_t y = 0; y < kHeight; ++y) {
                for (uint32_t x = 0; x < kWidth; ++x) {
                    core::at(wanted, at(x, y)) = x < edge ? vk::kMeterKey * kSpread : vk::kMeterKey / kSpread;
                }
            }
            return grey_picture(wanted);
        };
        // (the log mean: halves at the tiles' middle)
        const std::vector<float> even = halves(kWidth / 2);
        const bool even_filled = fill_picture(gpu, target, even);
        const std::vector<float> even_shown = shown_picture(gpu, target);
        const Agreement kept = compare_picture(even, even_shown, 1.0F, vk::kMeterKey, true, fixed);
        double before = 0.0;
        double after = 0.0;
        for (std::size_t i = 0; i < pixels; ++i) {
            before += std::log2(static_cast<double>(core::at(even, i)));
            after += std::log2(static_cast<double>(core::at(even, i) * core::at(kept.local, i)));
        }
        before /= static_cast<double>(pixels);
        after /= static_cast<double>(pixels);
        tally->check(even_filled && !even_shown.empty() && kept.off == 0 && std::abs(after - before) < 0.05,
                     text::format("halves 4 stops either side of the key: the log mean %.3f -> %.3f stops (kept), the "
                                  "pass the processor's (%d off)",
                                  before, after, kept.off));
        // (the edge inside a tile)
        constexpr uint32_t kEdge = 96;
        const std::vector<float> edged = halves(kEdge);
        const bool edged_filled = fill_picture(gpu, target, edged);
        const std::vector<float> edged_shown = shown_picture(gpu, target);
        const Agreement edge = compare_picture(edged, edged_shown, 1.0F, vk::kMeterKey, true, fixed);
        std::array<float, 2> low{100.0F, 100.0F};
        std::array<float, 2> high{-100.0F, -100.0F};
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                const std::size_t side = x < kEdge ? 0 : 1;
                const float stops = std::log2(core::at(edge.local, at(x, y)));
                core::at(low, side) = std::min(core::at(low, side), stops);
                core::at(high, side) = std::max(core::at(high, side), stops);
            }
        }
        const float limit = (vk::kLocalBlurredBlend * (1.0F - vk::kLocalHighlightContrast) * 8.0F) + 0.05F;
        const std::size_t left = at(kEdge - 1, kHeight / 2);
        const std::size_t right = at(kEdge, kHeight / 2);
        const float step = std::log2(core::at(edged, left) * core::at(edge.local, left)) -
                           std::log2(core::at(edged, right) * core::at(edge.local, right));
        constexpr float kKeptStep = 0.9F * 8.0F;
        tally->check(edged_filled && !edged_shown.empty() && edge.off == 0 &&
                         core::at(high, 0) - core::at(low, 0) <= limit && core::at(high, 1) - core::at(low, 1) <= limit &&
                         step >= kKeptStep,
                     text::format("an 8-stop edge inside a tile: each side's factor within %.2f / %.2f stops (the "
                                  "blurred share's %.2f), the edge's step %.2f of 8 stops kept, the pass the "
                                  "processor's (%d off)",
                                  static_cast<double>(core::at(high, 0) - core::at(low, 0)),
                                  static_cast<double>(core::at(high, 1) - core::at(low, 1)), static_cast<double>(limit),
                                  static_cast<double>(step), edge.off));
    }
    gpu.release_surface(target);
}

// (round NK) The key before round NK: Krawczyk's key ratio on the scene light (a / a at the reference day's average).
float old_key(float mean)
{
    const double white = meter_white_cd();
    const auto key = [white](double m) { return 1.03 - (2.0 / (2.0 + std::log10((std::max(m, 0.0) * white) + 1.0))); };
    return vk::kMeterKey * static_cast<float>(key(static_cast<double>(mean)) / key(0.18));
}

// (round ADAPT) CIECAM02 as published (CIE 159:2004), written out here apart from vulkan_hdr.cpp's: the
// luminance-level adaptation factor F_L at the adapting luminance `la` (cd/m^2)
double cie_adaptation_factor(double la)
{
    const double k = 1.0 / ((5.0 * la) + 1.0);
    const double k4 = std::pow(k, 4.0);
    return (0.2 * k4 * 5.0 * la) + (0.1 * std::pow(1.0 - k4, 2.0) * std::pow(5.0 * la, 1.0 / 3.0));
}

// (round ADAPT) CIECAM02's brightness Q of a grey sample at the background's luminance (Y_b 20 of the white, the
// adapting luminance `la` = L_W Y_b / 100), an average surround (F 1, c 0.69), fully adapted (D 1): the grey's cone signals
// after CAT02 are (Y, Y, Y), through M_HPE M_CAT02^-1 (M_CAT02's rows sum to 1, so its inverse keeps (1, 1, 1)) each
// Y x its M_HPE row's sum; then the post-adaptation compression, A, J and Q.
double cie_brightness(double la)
{
    constexpr double kYb = 20.0;
    constexpr double kYw = 100.0;
    constexpr double kC = 0.69;
    const double n = kYb / kYw;
    const double nbb = 0.725 * std::pow(1.0 / n, 0.2);
    const double z = 1.48 + std::sqrt(n);
    const double fl = cie_adaptation_factor(la);
    constexpr std::array<std::array<double, 3>, 3> kHpe{{{0.38971, 0.68898, -0.07868},
                                                         {-0.22981, 1.18340, 0.04641},
                                                         {0.0, 0.0, 1.0}}};
    constexpr std::array<double, 3> kSum{2.0, 1.0, 1.0 / 20.0};
    const auto achromatic = [&](double y) {
        double a = 0.0;
        for (std::size_t i = 0; i < 3; ++i) {
            const std::array<double, 3>& row = core::at(kHpe, i);
            const double cone = y * (core::at(row, 0) + core::at(row, 1) + core::at(row, 2));
            const double p = std::pow(fl * cone / 100.0, 0.42);
            a += core::at(kSum, i) * ((400.0 * p / (27.13 + p)) + 0.1);
        }
        return (a - 0.305) * nbb;
    };
    const double white = achromatic(kYw);
    const double j = 100.0 * std::pow(achromatic(kYb) / white, kC * z);
    return (4.0 / kC) * std::sqrt(j / 100.0) * (white + 4.0) * std::pow(fl, 0.25);
}

// (round ADAPT) The compensation curve (vulkan_hdr.h "The metering"): CIECAM02's incomplete adaptation - each metered
// average shown at its brightness over daylight's share of middle grey's displayed light; daylight keeps middle grey with
// any curve and a noon's exposure moves under ~0.1 stop; a brighter scene never shown darker; (round NK) a night street
// shown through the curve in use as the model says, and the meter's key is the processor's.
void check_night_key(render::Gpu& gpu, Tally* tally)
{
    text::print("the compensation curve through the curve in use (rounds NK, ADAPT):\n");
    const vk::ToneParameters aces = vk::tone_parameters({.on = true});
    const vk::ToneParameters shoulder = vk::tone_parameters({.on = true, .tonemap = 0});
    const double white_cd = meter_white_cd();
    // the model: F_L at the CIE's worked examples' adapting luminances (318.31 and 31.83 cd/m^2: 1.16754 and 0.54193),
    // and the curve's points - the share at each luminance - against this file's own CIECAM02
    {
        const bool factors = std::abs(cie_adaptation_factor(318.31) - 1.16754) < 5e-5 &&
                             std::abs(cie_adaptation_factor(31.83) - 0.54193) < 5e-5 &&
                             std::abs(vk::adaptation_factor(318.31) - 1.16754) < 5e-5 &&
                             std::abs(vk::adaptation_factor(31.83) - 0.54193) < 5e-5;
        double worst = 0.0;
        std::string points;
        for (const double cd : {0.004, 0.0176, 0.1, 0.24, 1.0, 3.36, 30.0, 300.0, 2833.0, 4726.0, 20000.0}) {
            const double model = cie_brightness(cd) / cie_brightness(0.18 * white_cd);
            const auto curve = static_cast<double>(vk::meter_shown_ratio(static_cast<float>(cd / white_cd)));
            worst = std::max(worst, std::abs(curve / model - 1.0));
            points += text::format(" %g: %.4f", cd, curve);
        }
        tally->check(factors && worst < 2e-4,
                     text::format("CIECAM02: F_L %.5f at 318.31 cd/m^2, %.5f at 31.83 (the CIE's worked examples 1.16754, "
                                  "0.54193); the curve's shares (cd/m^2: share of daylight's displayed grey)%s - at most "
                                  "%.2g off the model's",
                                  vk::adaptation_factor(318.31), vk::adaptation_factor(31.83), points.c_str(), worst));
    }
    // daylight: the reference day's average at middle grey exactly; a noon - the reference day's 18% world with the sun
    // from 45 degrees up (sin 45: half a stop under) to half a stop over it (brighter ground) - within 0.1 stop of
    // round NK's curve (Krawczyk's key); daylight further off moves with CIECAM02's brightness (the Stevens effect:
    // about 0.2 shown stops a stop), printed
    float worst_noon = 0.0F;
    for (float stops = -0.5F; stops <= 0.5F; stops += 0.125F) {
        const float mean = 0.18F * std::exp2(stops);
        worst_noon = std::max({worst_noon, std::abs(std::log2(vk::meter_key(mean, aces) / old_key(mean))),
                               std::abs(std::log2(vk::meter_key(mean, shoulder) / old_key(mean)))});
    }
    std::string daylight;
    for (float stops = -2.0F; stops <= 2.0F; stops += 1.0F) {
        const float mean = 0.18F * std::exp2(stops);
        daylight += text::format(" %+.0f: %+.3f", static_cast<double>(stops),
                                 static_cast<double>(std::log2(vk::meter_key(mean, aces) / old_key(mean))));
    }
    text::print("  daylight's exposure against round NK's, by stops from the reference day's average:%s\n",
                daylight.c_str());
    const float day_aces = vk::meter_key(0.18F, aces);
    const float day_shoulder = vk::meter_key(0.18F, shoulder);
    tally->check(std::abs(day_aces - vk::kMeterKey) < 1e-4F && std::abs(day_shoulder - vk::kMeterKey) < 1e-4F &&
                     worst_noon < 0.1F,
                 text::format("daylight: the reference day's key %.5f (ACES) / %.5f (shoulder); a noon (the reference "
                              "day's average +-0.5 stop) at most %.3f stops from round NK's key",
                              static_cast<double>(day_aces), static_cast<double>(day_shoulder),
                              static_cast<double>(worst_noon)));
    // monotonic: over 1e-12 - 1e7 of the unit (starlight's floor to a glare) the exposure never rises with the light
    // and the shown grey (the exposed average through the curve, the floor's clamp included) never falls
    {
        float last_stops = std::numeric_limits<float>::infinity();
        float last_shown = 0.0F;
        int rises = 0;
        int falls = 0;
        int steps = 0;
        float first = 0.0F;
        for (float mean = 1.0e-12F; mean < 1.0e7F; mean *= 1.05F) {
            const float stops = vk::meter_target_stops(mean, vk::kMeterMostStops, aces);
            const float shown = vk::shown_grey(aces, mean * std::exp2(stops));
            const bool rose = stops > last_stops + 1e-4F;
            const bool fell = shown < last_shown * (1.0F - 1e-4F);
            if ((rose || fell) && rises + falls == 0) {
                first = mean;
            }
            rises += rose ? 1 : 0;
            falls += fell ? 1 : 0;
            last_stops = stops;
            last_shown = shown;
            ++steps;
        }
        tally->check(rises == 0 && falls == 0,
                     text::format("monotonic over %d steps of 1e-12 - 1e7: the exposure rose %d times, the shown grey "
                                  "fell %d times (the first at %.3g cd/m^2)",
                                  steps, rises, falls, static_cast<double>(first) * white_cd));
    }
    // a night street at the user's Boston spot (metered 0.11 cd/m^2): with ACES shown within 15 % (encoded) of the
    // shoulder curve's picture with the key before (what the night looked like before ACES became the default)
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr) {
        tally->check(false, "a float target for the night key");
        return;
    }
    const std::array<uint32_t, 4> whole{0, 0, kWidth, kHeight};
    const std::size_t pixels = static_cast<std::size_t>(kWidth) * kHeight;
    constexpr float kPre = 4096.0F;
    const float white = meter_white_cd();
    render::rt::DayLight night;
    night.on = true;
    night.pre_exposure = kPre;
    constexpr uint64_t kNightCut = 21;
    night.cut = kNightCut;
    render::rt::set_day_light(night);
    render::rt::note_cut_shown(kNightCut);
    for (const float street : {0.11F, 0.005F}) {
        vk::set_hdr_settings({.on = true});
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const std::vector<float> grey = grey_picture(std::vector<float>(pixels, street / white * kPre));
        const bool filled = fill_picture(gpu, target, grey);
        const Metered seen = meter_pass(gpu, target, whole);
        const float mean = picture_mean(grey, kPre);
        const float key = vk::meter_key(mean, aces);
        const float before_key = old_key(mean);
        const std::array<float, 3> shoulder_shown = vk::tone_map_reference(shoulder, nullptr, {before_key, before_key, before_key});
        const float before = core::at(shoulder_shown, 0);
        const std::array<float, 3> aces_shown = vk::tone_map_reference(aces, nullptr, {before_key, before_key, before_key});
        const float aces_before = core::at(aces_shown, 0);
        const float shoulder_now = vk::meter_key(mean, shoulder);
        // (round PHOTOMETRY) a street lit less than the full moon's world (0.018 cd/m^2) is exposed at the camera's
        // least EV100 - the dark-adaptation floor -, not up to the curve's key: shown as that exposure shows it, darker
        const float target_stops = vk::meter_target_stops(mean, vk::kMeterMostStops, aces);
        const bool floored = target_stops < std::log2(key / mean) - 1e-3F;
        // (the local exposure on, as the pass: its factor on an even field off the key - local_exposure_reference)
        const std::vector<float> local =
            vk::local_exposure_reference(kWidth, kHeight, std::vector<float>(pixels, mean * std::exp2(target_stops)), key);
        const float exposed = mean * std::exp2(target_stops) * (local.empty() ? 1.0F : local.front());
        const std::array<float, 3> floor_picture = vk::tone_map_reference(aces, nullptr, {exposed, exposed, exposed});
        const float floor_shown = core::at(floor_picture, 0);
        const bool shown_right = floored ? std::abs(seen.shown - floor_shown) < 0.05F * floor_shown + (1.0F / kByteSteps) &&
                                               floor_shown < before
                                         : std::abs(seen.shown - before) < 0.15F * before && seen.shown > 1.3F * aces_before;
        tally->check(filled && seen.ran && std::abs(seen.reading.key - key) < 5e-3F * key && shown_right,
                     text::format("a night street at %.3g cd/m^2 with ACES: key %.4f (the processor's %.4f; %.2f stops "
                                  "under middle grey), shown %.0f of 255 - %s%.0f; the shoulder curve with the key before %.0f, "
                                  "ACES with the key before %.0f; the shoulder curve's key now %.4f (before %.4f)",
                                  static_cast<double>(mean * white), static_cast<double>(seen.reading.key),
                                  static_cast<double>(key), static_cast<double>(std::log2(vk::kMeterKey / key)),
                                  static_cast<double>(seen.shown * kByteSteps),
                                  floored ? "under the moonlit floor (the camera's least EV100), as it exposes it " : "the key's ",
                                  static_cast<double>((floored ? floor_shown : before) * kByteSteps),
                                  static_cast<double>(before * kByteSteps), static_cast<double>(aces_before * kByteSteps),
                                  static_cast<double>(shoulder_now), static_cast<double>(before_key)));
    }
    render::rt::set_day_light({});
    vk::set_hdr_settings({});
    gpu.release_surface(target);
}

// Only the viewport mapped; an 8-bit target and the setting off left alone.
void check_skips(render::Gpu& gpu, const std::vector<uint16_t>& values, Tally* tally)
{
    text::print("a viewport, an 8-bit target, the setting off:\n");
    constexpr float kTwoStops = 2.0F;
    vk::set_hdr_settings({.on = true, .exposure = kTwoStops, .exposure_adapt = 0.0F, .local_exposure = false});
    vk::set_hdr_lut({});
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    constexpr uint32_t kLeft = 64;
    constexpr uint32_t kTop = 32;
    constexpr uint32_t kSide = 64;
    std::vector<uint8_t> out;
    const bool ran = target != nullptr && fill(gpu, target, values) &&
                     run_pass(gpu, target, {kLeft, kTop, kSide, kSide}) == 1 && vk::read_surface(target, &out);
    tally->check(ran, "the pass over a 64 x 64 viewport");
    if (ran) {
        int inside_changed = 0;
        int outside_changed = 0;
        for (uint32_t row = 0; row < kHeight; ++row) {
            for (uint32_t column = 0; column < kWidth; ++column) {
                const std::size_t pixel = (static_cast<std::size_t>(row) * kWidth) + column;
                const bool inside =
                    column >= kLeft && column < kLeft + kSide && row >= kTop && row < kTop + kSide;
                const std::array<uint16_t, 3> in = pixel_inputs(values, pixel);
                bool changed = false;
                for (std::size_t channel = 0; channel < kChannels; ++channel) {
                    changed = changed || half_at(out, {.pixel = pixel, .channel = channel}) != core::at(in, channel);
                }
                (inside ? inside_changed : outside_changed) += changed ? 1 : 0;
            }
        }
        tally->check(outside_changed == 0 && std::cmp_greater(inside_changed, kSide * kSide / 2),
                     text::format("pixels changed: %d inside, %d outside", inside_changed, outside_changed));
    }
    if (target != nullptr) {
        gpu.release_surface(target);
    }
    // an 8-bit target: no pass
    GpuSurface* bytes = make_target(gpu, value::kFormatX8R8G8B8, 0, true);
    tally->check(bytes != nullptr && run_pass(gpu, bytes, {0, 0, kWidth, kHeight}) == 0, "an 8-bit target: no pass");
    if (bytes != nullptr) {
        gpu.release_surface(bytes);
    }
    // off: the listener gone
    vk::set_hdr_settings({});
    GpuSurface* floats = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    tally->check(floats != nullptr && run_pass(gpu, floats, {0, 0, kWidth, kHeight}) == 0, "rt_hdr off: no pass");
    if (floats != nullptr) {
        gpu.release_surface(floats);
    }
}

// --- four samples -------------------------------------------------------------------------------------------------

struct ScreenVertex {
    float x, y, z, rhw;
    uint32_t colour;
};

// The background cleared, then a triangle added twice (an additive blend: values above 1 in a float target).
void draw_triangles(render::Gpu& gpu)
{
    gpu.clear(0, nullptr, value::kClearTarget, kBackground, 1.0F, 0);
    gpu.set_render_state(GpuRenderState::kZEnable, 0);
    gpu.set_render_state(GpuRenderState::kZWriteEnable, 0);
    gpu.set_render_state(GpuRenderState::kLighting, 0);
    gpu.set_render_state(GpuRenderState::kCullMode, value::kCullNone);
    gpu.set_render_state(GpuRenderState::kAlphaTestEnable, 0);
    gpu.set_render_state(GpuRenderState::kFogEnable, 0);
    gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
    gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendOne);
    gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendOne);
    gpu.set_render_state(GpuRenderState::kBlendOp, value::kBlendOpAdd);
    gpu.set_vertex_format(kFvf);
    gpu.set_texture(0, nullptr);
    gpu.set_stage_state(0, GpuStageState::kColourOp, value::kOpSelectArg1);
    gpu.set_stage_state(0, GpuStageState::kColourArg1, value::kArgDiffuse);
    gpu.set_stage_state(0, GpuStageState::kAlphaOp, value::kOpSelectArg1);
    gpu.set_stage_state(0, GpuStageState::kAlphaArg1, value::kArgDiffuse);
    // (the background's own colour is cleared, not drawn: the triangle's sides cross the pixels at odd slopes)
    const std::array<ScreenVertex, 3> triangle{{
        {.x = 20.3F, .y = 10.7F, .z = 0.5F, .rhw = 1.0F, .colour = kTriangleColour},
        {.x = 230.6F, .y = 40.2F, .z = 0.5F, .rhw = 1.0F, .colour = kTriangleColour},
        {.x = 90.1F, .y = 120.9F, .z = 0.5F, .rhw = 1.0F, .colour = kTriangleColour},
    }};
    for (int pass = 0; pass < 2; ++pass) {
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 1, triangle.data(), sizeof(ScreenVertex));
    }
    gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
}

std::array<float, 3> colour_of(uint32_t argb);

// (round F - a linear, scene-referred frame) In a world view (rt::view_begins .. its tone mapping) the game's draws
// write linear light: a clear to A, a quad of B over it at alpha 0.5 - the scene buffer holds the mean of their light
// (A^2.2 + B^2.2) / 2, not of their display values; the tone mapping (white point 1, no exposure) shows it as that
// light encoded once. Outside a view (the 2D) the same draws blend the display's colours, as the original's.
void check_linear_blend(render::Gpu& gpu, Tally* tally)
{
    constexpr uint32_t kA = 0xFF2060C0;
    constexpr uint32_t kB = 0x80E0A020; // (alpha 0.5)
    vk::HdrSettings settings{.on = true, .tonemap = 0, .exposure_adapt = 0.0F, .local_exposure = false};
    settings.white_point = 1.0F;
    vk::set_hdr_settings(settings);
    vk::set_hdr_lut({});
    GpuSurface* target = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    if (target == nullptr) {
        tally->check(false, "a float target for the linear blend");
        return;
    }
    const auto draw = [&gpu, target](bool world) {
        gpu.begin_scene();
        gpu.set_render_target(0, target);
        gpu.set_depth_surface(nullptr);
        if (world) {
            render::rt::view_begins(view_of({0, 0, kWidth, kHeight}));
        }
        gpu.clear(0, nullptr, value::kClearTarget, kA, 1.0F, 0);
        gpu.set_render_state(GpuRenderState::kZEnable, 0);
        gpu.set_render_state(GpuRenderState::kZWriteEnable, 0);
        gpu.set_render_state(GpuRenderState::kLighting, 0);
        gpu.set_render_state(GpuRenderState::kCullMode, value::kCullNone);
        gpu.set_render_state(GpuRenderState::kAlphaTestEnable, 0);
        gpu.set_render_state(GpuRenderState::kFogEnable, 0);
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 1);
        gpu.set_render_state(GpuRenderState::kSrcBlend, value::kBlendSrcAlpha);
        gpu.set_render_state(GpuRenderState::kDestBlend, value::kBlendInvSrcAlpha);
        gpu.set_render_state(GpuRenderState::kBlendOp, value::kBlendOpAdd);
        gpu.set_vertex_format(kFvf);
        gpu.set_texture(0, nullptr);
        gpu.set_stage_state(0, GpuStageState::kColourOp, value::kOpSelectArg1);
        gpu.set_stage_state(0, GpuStageState::kColourArg1, value::kArgDiffuse);
        gpu.set_stage_state(0, GpuStageState::kAlphaOp, value::kOpSelectArg1);
        gpu.set_stage_state(0, GpuStageState::kAlphaArg1, value::kArgDiffuse);
        constexpr float kRight = static_cast<float>(kWidth);
        constexpr float kBottom = static_cast<float>(kHeight);
        const std::array<ScreenVertex, 6> quad{{
            {.x = 0.0F, .y = 0.0F, .z = 0.5F, .rhw = 1.0F, .colour = kB},
            {.x = kRight, .y = 0.0F, .z = 0.5F, .rhw = 1.0F, .colour = kB},
            {.x = 0.0F, .y = kBottom, .z = 0.5F, .rhw = 1.0F, .colour = kB},
            {.x = kRight, .y = 0.0F, .z = 0.5F, .rhw = 1.0F, .colour = kB},
            {.x = kRight, .y = kBottom, .z = 0.5F, .rhw = 1.0F, .colour = kB},
            {.x = 0.0F, .y = kBottom, .z = 0.5F, .rhw = 1.0F, .colour = kB},
        }};
        gpu.draw_from_memory(render::GpuPrimitive::kTriangleList, 2, quad.data(), sizeof(ScreenVertex));
        gpu.set_render_state(GpuRenderState::kAlphaBlendEnable, 0);
        gpu.end_scene();
    };
    const auto middle = [](const std::vector<uint8_t>& bytes) {
        const std::size_t pixel = (static_cast<std::size_t>(kHeight / 2) * kWidth) + (kWidth / 2);
        std::array<float, 3> rgb{};
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            core::at(rgb, channel) = from_half(half_at(bytes, {.pixel = pixel, .channel = channel}));
        }
        return rgb;
    };
    const std::array<float, 3> a = colour_of(kA);
    const std::array<float, 3> b = colour_of(kB);
    // the world's: linear light
    draw(true);
    std::vector<uint8_t> scene;
    const bool scene_read = vk::read_surface(target, &scene);
    const std::array<float, 3> held = scene_read ? middle(scene) : std::array<float, 3>{};
    bool light_mean = scene_read;
    bool not_display_mean = false;
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        const float want = 0.5F * (render::rt::linear_from_display(core::at(a, channel)) +
                                   render::rt::linear_from_display(core::at(b, channel)));
        light_mean = light_mean && std::abs(core::at(held, channel) - want) < (want * 0.01F) + kSlack;
        const float display_mean = render::rt::linear_from_display(0.5F * (core::at(a, channel) + core::at(b, channel)));
        not_display_mean = not_display_mean || std::abs(core::at(held, channel) - display_mean) > 0.01F;
    }
    tally->check(light_mean && not_display_mean,
                 text::format("a world view's blend in linear light: %.4f %.4f %.4f - the mean of the two colours' light, "
                              "not of their display values",
                              static_cast<double>(core::at(held, 0)), static_cast<double>(core::at(held, 1)),
                              static_cast<double>(core::at(held, 2))));
    // its tone mapping: the light encoded once
    gpu.begin_scene();
    gpu.set_render_target(0, target);
    gpu.set_depth_surface(nullptr);
    render::rt::world_view_drawn(view_of({0, 0, kWidth, kHeight}));
    gpu.end_scene();
    std::vector<uint8_t> shown_bytes;
    const bool shown_read = vk::read_surface(target, &shown_bytes);
    const std::array<float, 3> shown = shown_read ? middle(shown_bytes) : std::array<float, 3>{};
    bool encoded = shown_read;
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        const float want = render::rt::display_from_linear(core::at(held, channel));
        encoded = encoded && std::abs(core::at(shown, channel) - want) < kStep;
    }
    tally->check(encoded, text::format("... shown as its light encoded once: %.4f %.4f %.4f",
                                       static_cast<double>(core::at(shown, 0)), static_cast<double>(core::at(shown, 1)),
                                       static_cast<double>(core::at(shown, 2))));
    // outside a view (the 2D): the display's colours, blended as the original's
    draw(false);
    std::vector<uint8_t> flat;
    const bool flat_read = vk::read_surface(target, &flat);
    const std::array<float, 3> plain = flat_read ? middle(flat) : std::array<float, 3>{};
    bool display_blend = flat_read;
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        const float want = 0.5F * (core::at(a, channel) + core::at(b, channel));
        display_blend = display_blend && std::abs(core::at(plain, channel) - want) < kStep;
    }
    tally->check(display_blend, "outside a world view (the 2D): the display's colours blended, as the original's");
    gpu.release_surface(target);
}

std::array<float, 3> colour_of(uint32_t argb)
{
    constexpr uint32_t kRedShift = 16;
    constexpr uint32_t kGreenShift = 8;
    return {static_cast<float>((argb >> kRedShift) & kByteMask) / kByteSteps,
            static_cast<float>((argb >> kGreenShift) & kByteMask) / kByteSteps,
            static_cast<float>(argb & kByteMask) / kByteSteps};
}

// Inside the triangle: the background with the triangle's colour added twice.
std::array<float, 3> inside_colour()
{
    const std::array<float, 3> background = colour_of(kBackground);
    const std::array<float, 3> added = colour_of(kTriangleColour);
    constexpr float kTimesAdded = 2.0F;
    std::array<float, 3> inside{};
    for (std::size_t channel = 0; channel < inside.size(); ++channel) {
        core::at(inside, channel) = core::at(background, channel) + (kTimesAdded * core::at(added, channel));
    }
    return inside;
}

void check_multisampled(render::Gpu& gpu, Tally* tally)
{
    text::print("four samples:\n");
    const vk::HdrSettings settings{.on = true, .exposure = 1.0F, .exposure_adapt = 0.0F, .local_exposure = false};
    vk::set_hdr_settings(settings);
    vk::set_hdr_lut({});
    const vk::ToneParameters parameters = vk::tone_parameters(settings);
    GpuSurface* msaa = make_target(gpu, value::kFormatA16B16G16R16F, kFourSamples, false);
    GpuSurface* before = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    GpuSurface* after = make_target(gpu, value::kFormatA16B16G16R16F, 0, true);
    GpuSurface* bytes = make_target(gpu, value::kFormatA8R8G8B8, 0, true);
    if (msaa == nullptr || before == nullptr || after == nullptr || bytes == nullptr) {
        tally->check(false, "the targets made");
        for (GpuSurface* surface : {msaa, before, after, bytes}) {
            if (surface != nullptr) {
                gpu.release_surface(surface);
            }
        }
        return;
    }
    gpu.begin_scene();
    gpu.set_render_target(0, msaa);
    gpu.set_depth_surface(nullptr);
    gpu.set_viewport({.x = 0, .y = 0, .width = kWidth, .height = kHeight, .min_z = 0.0F, .max_z = 1.0F});
    draw_triangles(gpu);
    const bool resolved_before = gpu.copy_surface(msaa, nullptr, before, nullptr, value::kFilterNone) == value::kResultOk;
    const uint64_t passes = vk::tone_map_passes();
    gpu.set_render_target(0, msaa);
    render::rt::world_view_drawn(view_of({0, 0, kWidth, kHeight}));
    const bool mapped = vk::tone_map_passes() == passes + 1;
    const bool resolved_after = gpu.copy_surface(msaa, nullptr, after, nullptr, value::kFilterNone) == value::kResultOk;
    const bool converted = gpu.copy_surface(msaa, nullptr, bytes, nullptr, value::kFilterNone) == value::kResultOk;
    gpu.set_render_target(0, nullptr);
    gpu.end_scene();
    tally->check(resolved_before && mapped && resolved_after,
                 "drawn, resolved, the pass recorded on the multisampled target, resolved again");
    tally->check(converted, "the multisampled float target copied into an 8-bit render target");
    std::vector<uint8_t> was;
    std::vector<uint8_t> now;
    std::vector<uint8_t> eight;
    const bool read = vk::read_surface(before, &was) && vk::read_surface(after, &now) && vk::read_surface(bytes, &eight);
    tally->check(read, "the resolves read back");
    if (read) {
        const std::array<float, 3> background = colour_of(kBackground);
        const std::array<float, 3> shape = inside_colour();
        const std::array<float, 3> mapped_background = vk::tone_map_reference(parameters, nullptr, background);
        const std::array<float, 3> mapped_shape = vk::tone_map_reference(parameters, nullptr, shape);
        float brightest = 0.0F;
        int edges = 0;
        int wrong = 0;
        int bad_coverage = 0;
        int byte_wrong = 0;
        for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kWidth) * kHeight; ++pixel) {
            const float red = from_half(half_at(was, {.pixel = pixel, .channel = 0}));
            brightest = std::max({brightest, red});
            const float covered =
                (red - core::at(background, 0)) / (core::at(shape, 0) - core::at(background, 0)) * kFourSamples;
            const float samples = std::round(covered);
            if (std::abs(covered - samples) > kCoverageSlack || samples < 0.0F || samples > kFourSamples) {
                ++bad_coverage;
                continue;
            }
            const float part = samples / kFourSamples;
            edges += samples > 0.0F && samples < kFourSamples ? 1 : 0;
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float expected = (core::at(mapped_shape, channel) * part) + (core::at(mapped_background, channel) * (1.0F - part));
                const float got = from_half(half_at(now, {.pixel = pixel, .channel = channel}));
                if (std::abs(got - expected) > kStep + kSlack) {
                    ++wrong;
                }
                // the 8-bit copy (BGRA): the float resolve rounded
                const auto byte = static_cast<int>(core::at(eight, (pixel * kBytePixelBytes) + (2 - channel)));
                if (std::abs(byte - static_cast<int>(std::lround(std::clamp(got, 0.0F, 1.0F) * kByteSteps))) > 1) {
                    ++byte_wrong;
                }
            }
        }
        tally->check(brightest > kAboveOne, text::format("the float resolve keeps values above 1 (brightest red %.3f)",
                                                     static_cast<double>(brightest)));
        tally->check(bad_coverage == 0, text::format("every pixel's coverage read from the resolve (%d not)", bad_coverage));
        tally->check(wrong == 0 && edges > kLeastEdges,
                     text::format("each pixel the mean of its mapped samples, %d edge pixels among them (%d off)", edges, wrong));
        tally->check(byte_wrong == 0, text::format("the 8-bit copy within a step of the float resolve (%d off)", byte_wrong));
    }
    for (GpuSurface* surface : {msaa, before, after, bytes}) {
        gpu.release_surface(surface);
    }
}

// --- the back buffer ------------------------------------------------------------------------------------------------

void check_back_buffer(render::Gpu& gpu, Tally* tally)
{
    text::print("the back buffer:\n");
    const vk::HdrSettings settings{.on = true, .exposure = 1.0F, .exposure_adapt = 0.0F, .local_exposure = false};
    vk::set_hdr_settings(settings);
    vk::set_hdr_lut({});
    GpuSurface* back = nullptr;
    render::GpuSurfaceDesc desc{};
    const bool have = gpu.back_buffer(&back) == value::kResultOk && back != nullptr &&
                      gpu.surface_desc(back, &desc) == value::kResultOk;
    tally->check(have && desc.format == value::kFormatX8R8G8B8,
                 "its format reported as the settings' X8R8G8B8");
    {
        vk::Backend& state = vk::backend();
        const std::scoped_lock lock(state.mutex);
        tally->check(state.back_buffer != nullptr && state.back_buffer->image.format == vk::kHdrFormat,
                     "its image 16-bit float");
    }
    if (!have) {
        return;
    }
    gpu.begin_scene();
    gpu.set_render_target(0, back);
    gpu.set_depth_surface(nullptr);
    gpu.set_viewport({.x = 0, .y = 0, .width = kWidth, .height = kHeight, .min_z = 0.0F, .max_z = 1.0F});
    draw_triangles(gpu);
    const uint64_t passes = vk::tone_map_passes();
    render::rt::world_view_drawn(view_of({0, 0, kWidth, kHeight}));
    tally->check(vk::tone_map_passes() == passes + 1, "the pass recorded on the back buffer");
    gpu.end_scene();
    // the screenshot's read: the back buffer into a system-memory surface
    GpuSurface* system = nullptr;
    std::vector<uint8_t> shot;
    if (gpu.create_offscreen_surface(kWidth, kHeight, desc.format, value::kPoolSystemMemory, &system) == value::kResultOk &&
        gpu.read_render_target(back, system) == value::kResultOk) {
        render::GpuLockedRect locked{};
        if (gpu.lock_surface(system, &locked, nullptr, value::kLockReadOnly) == value::kResultOk) {
            const std::span<const uint8_t> from(static_cast<const uint8_t*>(locked.bits),
                                                static_cast<std::size_t>(kWidth) * kHeight * kBytePixelBytes);
            shot.assign(from.begin(), from.end());
            gpu.unlock_surface(system);
        }
    }
    tally->check(!shot.empty(), "the screenshot's read of the back buffer");
    const bool presented = gpu.present() == value::kResultOk;
    tally->check(presented, "presented (blitted from float into the swapchain)");
    std::vector<uint8_t> front;
    GpuSurface* screen = nullptr;
    render::GpuSize display{};
    if (gpu.display_size(&display) == value::kResultOk &&
        gpu.create_offscreen_surface(display.width, display.height, value::kFormatA8R8G8B8, value::kPoolScratch, &screen) ==
            value::kResultOk &&
        gpu.read_front_buffer(screen) == value::kResultOk) {
        render::GpuLockedRect locked{};
        if (gpu.lock_surface(screen, &locked, nullptr, value::kLockReadOnly) == value::kResultOk) {
            const auto pitch = static_cast<std::size_t>(locked.pitch);
            const std::span<const uint8_t> whole(static_cast<const uint8_t*>(locked.bits),
                                                 pitch * static_cast<std::size_t>(display.height));
            for (uint32_t row = 0; row < kHeight; ++row) {
                const std::span<const uint8_t> line =
                    whole.subspan(static_cast<std::size_t>(row) * pitch, static_cast<std::size_t>(kWidth) * kBytePixelBytes);
                front.insert(front.end(), line.begin(), line.end());
            }
            gpu.unlock_surface(screen);
        }
    }
    tally->check(!front.empty(), "read_front_buffer");
    if (!shot.empty()) {
        const vk::ToneParameters parameters = vk::tone_parameters(settings);
        const std::array<float, 3> inside = vk::tone_map_reference(parameters, nullptr, inside_colour());
        const std::array<float, 3> outside = vk::tone_map_reference(parameters, nullptr, colour_of(kBackground));
        // the triangle's middle and a corner of the background
        constexpr std::size_t kInsidePixel = (60 * kWidth) + 110;
        constexpr std::size_t kOutsidePixel = (120 * kWidth) + 250;
        int wrong = 0;
        for (const auto& [pixel, wanted] : {std::pair{kInsidePixel, inside}, std::pair{kOutsidePixel, outside}}) {
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const int expected = static_cast<int>(std::lround(core::at(wanted, channel) * kByteSteps));
                const int got = core::at(shot, (pixel * kBytePixelBytes) + (2 - channel));
                wrong += std::abs(got - expected) > 1 ? 1 : 0;
                if (!front.empty()) {
                    wrong += std::abs(static_cast<int>(core::at(front, (pixel * kBytePixelBytes) + (2 - channel))) - expected) > 1 ? 1 : 0;
                }
            }
        }
        tally->check(wrong == 0, "the shot and the front buffer show the mapped colours as bytes (inside and outside "
                                 "the triangle, within a step)");
    }
    for (GpuSurface* surface : {system, screen, back}) {
        if (surface != nullptr) {
            gpu.release_surface(surface);
        }
    }
}

// --- the cost ------------------------------------------------------------------------------------------------------

// The pass's time on the device over a 1920 x 1080 float target (one sample, then four), from timestamps around
// kTimedPasses passes: printed, not checked.
void measure_cost(render::Gpu& gpu)
{
    constexpr uint32_t kTimedWidth = 1920;
    constexpr uint32_t kTimedHeight = 1080;
    constexpr int kTimedPasses = 20;
    constexpr double kNanosecondsPerMillisecond = 1.0e6;
    vk::set_hdr_settings({.on = true});
    vk::set_hdr_lut({});
    vk::Backend& state = vk::backend();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(state.context.physical_device(), &properties);
    if (properties.limits.timestampComputeAndGraphics == VK_FALSE) {
        text::print("the cost: no timestamps on this device\n");
        return;
    }
    VkQueryPool pool = VK_NULL_HANDLE;
    const VkQueryPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .pNext = nullptr,
                                     .flags = 0,
                                     .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = 2,
                                     .pipelineStatistics = 0};
    if (vkCreateQueryPool(state.context.device(), &info, nullptr, &pool) != VK_SUCCESS) {
        return;
    }
    for (const uint32_t samples : {0U, kFourSamples}) {
        GpuSurface* target = nullptr;
        if (gpu.create_render_target({.width = kTimedWidth,
                                      .height = kTimedHeight,
                                      .format = value::kFormatA16B16G16R16F,
                                      .samples = samples,
                                      .quality = 0,
                                      .lockable_or_discard = false},
                                     &target) != value::kResultOk) {
            continue;
        }
        gpu.begin_scene();
        gpu.set_render_target(0, target);
        gpu.set_depth_surface(nullptr);
        gpu.clear(0, nullptr, value::kClearTarget, kBackground, 1.0F, 0);
        render::rt::world_view_drawn(view_of({0, 0, kTimedWidth, kTimedHeight})); // (the pipeline and copy made first)
        {
            const std::scoped_lock lock(state.mutex);
            VkCommandBuffer commands = vk::outside_pass(state);
            vkCmdResetQueryPool(commands, pool, 0, 2);
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, 0);
        }
        for (int i = 0; i < kTimedPasses; ++i) {
            render::rt::world_view_drawn(view_of({0, 0, kTimedWidth, kTimedHeight}));
        }
        std::array<uint64_t, 2> stamps{};
        {
            const std::scoped_lock lock(state.mutex);
            vkCmdWriteTimestamp(vk::outside_pass(state), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, 1);
            vk::finish_work(state);
            vkGetQueryPoolResults(state.context.device(), pool, 0, 2, sizeof(stamps), stamps.data(), sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        }
        gpu.set_render_target(0, nullptr);
        gpu.end_scene();
        gpu.release_surface(target);
        const double each = static_cast<double>(stamps.back() - stamps.front()) * static_cast<double>(properties.limits.timestampPeriod) /
                            kNanosecondsPerMillisecond / kTimedPasses;
        text::print("the cost: %.3f ms a pass at %ux%u, %u sample%s (the copy, the meter and the curve)\n", each, kTimedWidth,
                    kTimedHeight, samples == 0 ? 1U : samples, samples == 0 ? "" : "s");
    }
    vkDestroyQueryPool(state.context.device(), pool, nullptr);
}

// (round U0 COLOUR) The grey card through the curve: a neutral grey stays neutral at every exposure - the shoulder, the
// ACES fit (its matrices' rows sum to 1), saturation and contrast at their defaults - each channel within 1 / 1000 of the
// others (the pass is the processor's twin within a step: check_curve).
void check_grey_card(Tally* tally)
{
    double worst = 0.0;
    for (const unsigned curve : {0U, 1U, 2U}) {
        vk::HdrSettings settings;
        settings.on = true;
        settings.tonemap = curve;
        const vk::ToneParameters parameters = vk::tone_parameters(settings);
        for (float grey = 1.0e-4F; grey < 64.0F; grey *= 1.5F) {
            const std::array<float, 3> mapped = vk::tone_map_reference(parameters, nullptr, {grey, grey, grey});
            const float most = std::max({mapped[0], mapped[1], mapped[2]});
            const float least = std::min({mapped[0], mapped[1], mapped[2]});
            worst = std::max(worst, static_cast<double>(most - least));
        }
    }
    tally->check(worst <= 1.0e-3, text::format("the grey card through each curve (shoulder, ACES, Hill's ACES) from 1e-4 to 64: "
                                               "the channels apart by at most %.2g (within 1e-3)",
                                               worst));
}

// (round U0b LIGHT COLOUR - engine/gfx/rt_white_balance.h) The camera's auto white balance, on the processor (the white
// meter's twins): a grey card under a white lamp's light comes out neutral once the camera has adapted to that light
// (2 700 - 10 000 K); under low-pressure sodium (1 800 K - past the camera's range) it stays warm; a green sign's light
// (Barcelona's, Duv +0.06) moves the white only along the locus - the green stays green; the adaptation is exponential in
// mired with no overshoot; the black body at D65's temperature is near the identity.
void check_white_balance(Tally* tally)
{
    namespace rt = render::rt;
    const auto shares = [](const rt::AwbRgb& c) {
        const float sum = c[0] + c[1] + c[2];
        return sum > 0.0F ? rt::AwbRgb{c[0] / sum, c[1] / sum, c[2] / sum} : rt::AwbRgb{};
    };
    const auto light_at = [](float kelvin) {
        const std::array<float, 3> light = rt::blackbody_colour(kelvin);
        return rt::AwbRgb{light[0], light[1], light[2]};
    };
    const auto balanced = [&light_at](float kelvin) {
        const rt::AwbRgb light = light_at(kelvin);
        const rt::AwbRgb grey{0.18F * light[0], 0.18F * light[1], 0.18F * light[2]}; // (an 18 % grey card under it)
        return rt::awb_apply(rt::awb_matrix(rt::awb_target_kelvin(light)), grey);
    };
    float worst = 0.0F;
    for (const float kelvin : {2700.0F, 3000.0F, 4000.0F, 5000.0F, 6504.0F, 8000.0F, 10000.0F}) {
        const rt::AwbRgb s = shares(balanced(kelvin));
        constexpr float kThird = 1.0F / 3.0F;
        worst = std::max({worst, std::abs(s[0] - kThird), std::abs(s[1] - kThird), std::abs(s[2] - kThird)});
    }
    tally->check(worst <= 0.003F,
                 text::format("(round U0b) a grey card under a white lamp's light (2 700 - 10 000 K), the camera adapted "
                              "to that light: neutral - each channel's share within %.4f of a third (0.003: McCamy's CCT "
                              "against Kim's locus)",
                              static_cast<double>(worst)));
    {
        const rt::AwbRgb sodium = shares(balanced(1800.0F));
        tally->check(rt::awb_target_kelvin(light_at(1800.0F)) == rt::kAwbLeastKelvin && sodium[0] > sodium[2] + 0.1F,
                     text::format("(round U0b) low-pressure sodium (1 800 K, past the camera's %.0f K): balanced to the "
                                  "range's end - a grey card stays warm, %.3f / %.3f / %.3f",
                                  static_cast<double>(rt::kAwbLeastKelvin), static_cast<double>(sodium[0]),
                                  static_cast<double>(sodium[1]), static_cast<double>(sodium[2])));
    }
    {
        // a grey wall lit by Barcelona's green sign light (0.16 / 0.62 / 0.22) and a white street light (4 000 K): the
        // camera balances along the locus only
        const rt::AwbRgb street = light_at(4000.0F);
        const rt::AwbRgb green{0.32F, 1.24F, 0.44F};
        const rt::AwbRgb mixed{green[0] + street[0], green[1] + street[1], green[2] + street[2]};
        const float target = rt::awb_target_kelvin(mixed);
        const rt::AwbRgb lit_by_sign = shares(rt::awb_apply(rt::awb_matrix(target), green));
        tally->check(target > 0.0F && lit_by_sign[1] > 0.5F,
                     text::format("(round U0b) a green sign's light among white: the white set to %.0f K along the "
                                  "locus, the sign's light still green - %.3f / %.3f / %.3f (its own 0.16 / 0.62 / 0.22)",
                                  static_cast<double>(target), static_cast<double>(lit_by_sign[0]),
                                  static_cast<double>(lit_by_sign[1]), static_cast<double>(lit_by_sign[2])));
    }
    {
        // (round FOUNLOOK) a daylit hall (6 500 K on 70 % of the samples) with a molten pool's glow (1 450 K, 10 x as bright,
        // on 30 %): the glow doesn't vote - the white is the hall's daylight, a grey card by the pool stays warm. A street
        // lit by sodium alone (nothing votes): all of it is the estimate - the range's warm end, as before.
        const rt::AwbRgb day = light_at(6500.0F);
        const rt::AwbRgb glow = light_at(1450.0F);
        rt::AwbRgb voted{};
        rt::AwbRgb all{};
        for (int sample = 0; sample < 10; ++sample) {
            const bool molten = sample < 3;
            rt::AwbRgb light = molten ? glow : day;
            for (float& c : light) {
                c *= molten ? 10.0F : 1.0F;
            }
            for (std::size_t c = 0; c < 3; ++c) {
                core::at(all, c) += core::at(light, c);
                if (rt::awb_votes(light)) {
                    core::at(voted, c) += core::at(light, c);
                }
            }
        }
        const float hall = rt::awb_estimate_kelvin(voted, all);
        const float summed = rt::awb_target_kelvin(all);
        const rt::AwbRgb by_pool = shares(rt::awb_apply(rt::awb_matrix(hall), glow));
        const rt::AwbRgb sodium = light_at(1800.0F);
        const float street = rt::awb_estimate_kelvin({}, sodium);
        tally->check(std::abs(hall - 6500.0F) < 100.0F && summed < 3000.0F && by_pool[0] > by_pool[2] + 0.3F &&
                         !rt::awb_votes(glow) && rt::awb_votes(day) && street == rt::kAwbLeastKelvin,
                     text::format("(round FOUNLOOK) a daylit hall with a molten pool's glow (10 x as bright on 30 %% of "
                                  "it): the white %.0f K (all of it summed: %.0f K), a grey card by the pool %.3f / %.3f / "
                                  "%.3f; sodium alone: %.0f K",
                                  static_cast<double>(hall), static_cast<double>(summed), static_cast<double>(by_pool[0]),
                                  static_cast<double>(by_pool[1]), static_cast<double>(by_pool[2]),
                                  static_cast<double>(street)));
    }
    {
        // from daylight toward a 3 000 K hall: 1 - 1/e of the way (in mired) after kAwbSeconds, frame by frame never past
        // it; a start (0) at the target
        const float start = rt::kAwbDisplayKelvin;
        const float after = rt::awb_adapt(start, 3000.0F, rt::kAwbSeconds);
        const double moved = ((1.0e6 / after) - (1.0e6 / start)) / ((1.0e6 / 3000.0) - (1.0e6 / start));
        float k = start;
        bool monotonic = true;
        constexpr int kFrames = 600;
        for (int frame = 0; frame < kFrames; ++frame) {
            const float next = rt::awb_adapt(k, 3000.0F, 1.0F / 60.0F);
            monotonic = monotonic && next <= k && next >= 3000.0F;
            k = next;
        }
        tally->check(std::abs(moved - (1.0 - std::exp(-1.0))) < 1e-3 && monotonic &&
                         rt::awb_adapt(0.0F, 3000.0F, 0.5F) == 3000.0F,
                     text::format("(round U0b) the white adapts like a camera's: %.3f of the way (in mired) after %.1f s "
                                  "(1 - 1/e), frame by frame toward it with no overshoot (%.0f K after 10 s)",
                                  moved, static_cast<double>(rt::kAwbSeconds), static_cast<double>(k)));
    }
    {
        // D65's own white (r = g = b) with the camera at D65's temperature on the locus: D65 sits 0.003 Duv above the
        // Planckian locus, so it comes out a little green (the camera corrects along the locus only)
        const rt::AwbRgb s = shares(rt::awb_apply(rt::awb_matrix(rt::kAwbDisplayKelvin), {1.0F, 1.0F, 1.0F}));
        tally->check(std::abs(s[0] - s[2]) < 0.02F && s[1] < 0.35F,
                     text::format("(round U0b) daylight's white (D65) with the camera at 6 504 K on the locus: %.4f / %.4f / "
                                  "%.4f (D65's 0.003 Duv above the locus left)",
                                  static_cast<double>(s[0]), static_cast<double>(s[1]), static_cast<double>(s[2])));
    }
}

void check_cube_files(Tally* tally)
{
    text::print(".cube files:\n");
    vk::GradeLut lut;
    std::string error;
    constexpr std::size_t kCorners = 8;
    tally->check(vk::parse_cube("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n", &lut, &error) &&
                     lut.size == 2 && lut.entries.size() == kCorners,
                 "a 2^3 identity read");
    const vk::ToneParameters clip = vk::tone_parameters({.on = true, .tonemap = 0, .white_point = 1.0F});
    constexpr std::array<float, 3> kSome{0.25F, 0.5F, 0.75F};
    constexpr float kExact = 1e-5F;
    // (round F: the reference takes linear light - kSome's light, encoded once, is kSome)
    const std::array<float, 3> graded = vk::tone_map_reference(
        clip, &lut,
        {render::rt::linear_from_display(core::at(kSome, 0)), render::rt::linear_from_display(core::at(kSome, 1)),
         render::rt::linear_from_display(core::at(kSome, 2))});
    bool same = true;
    for (std::size_t channel = 0; channel < kSome.size(); ++channel) {
        same = same && std::abs(core::at(graded, channel) - core::at(kSome, channel)) < kExact;
    }
    tally->check(same, "the identity table changes nothing");
    const std::array<std::pair<const char*, const char*>, 3> refused{{
        {"a 1D table", "LUT_1D_SIZE 2\n0 0 0\n1 1 1\n"},
        {"a short table", "LUT_3D_SIZE 2\n0 0 0\n1 1 1\n"},
        {"no size", "0 0 0\n"},
    }};
    for (const auto& [name, cube] : refused) {
        error.clear();
        const bool read = vk::parse_cube(cube, &lut, &error);
        tally->check(!read && !error.empty(), text::format("%s refused: %s", name, error.c_str()));
    }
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

bool open_device(const Options& options, SDL_Window* window)
{
    vk::set_context_options({.validation = options.validation, .device_index = options.device, .on_message = print_line},
                            window);
    // (on before the device: its back buffer made in floats)
    vk::set_hdr_settings({.on = true});
    render::GpuContext& context = vk::gpu_context();
    if (!context.create_instance()) {
        text::print("the device could not be opened\n");
        return false;
    }
    const vk::Backend& state = vk::backend();
    text::print("validation layer: %s\n", state.context.validation_on() ? "on" : "off (not installed, or not asked for)");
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
    tally.check(render::rt::hdr_colour(), "rt::hdr_colour() set by the device");
    render::Gpu& gpu = vk::gpu();
    const std::vector<uint16_t> values = input_values();
    const vk::GradeLut lut = test_lut();
    // (the curve's cases unmetered - check_meter has the meter)
    const vk::HdrSettings defaults{.on = true, .tonemap = 0, .exposure_adapt = 0.0F, .local_exposure = false};
    vk::HdrSettings clip = defaults;
    clip.white_point = 1.0F;
    vk::HdrSettings brighter = defaults;
    constexpr float kBrighter = 2.0F;
    constexpr float kDarker = -1.5F;
    constexpr float kLessSaturated = 0.5F;
    constexpr float kMoreContrast = 1.3F;
    constexpr float kWideWhite = 4.0F;
    constexpr float kHalfStop = 0.5F;
    brighter.exposure = kBrighter;
    vk::HdrSettings darker = defaults;
    darker.exposure = kDarker;
    vk::HdrSettings aces = defaults;
    aces.tonemap = 1;
    vk::HdrSettings aces_fit = defaults; // (round EX: the default curve)
    aces_fit.tonemap = 2;
    vk::HdrSettings graded = defaults;
    graded.saturation = kLessSaturated;
    graded.contrast = kMoreContrast;
    vk::HdrSettings wide = defaults;
    wide.white_point = kWideWhite;
    vk::HdrSettings lut_case = defaults;
    lut_case.exposure = kHalfStop;
    const std::array<CurveCase, 9> curves{{
        {.name = "the shoulder (rt_tonemap 0, white point 1.25)", .settings = defaults},
        {.name = "ACES - the reference rendering and sRGB output transforms (rt_tonemap 2)", .settings = aces_fit},
        {.name = "white point 1: a clip", .settings = clip},
        {.name = "exposure +2", .settings = brighter},
        {.name = "exposure -1.5", .settings = darker},
        {.name = "ACES - Narkowicz's fit (rt_tonemap 1)", .settings = aces},
        {.name = "saturation 0.5, contrast 1.3", .settings = graded},
        {.name = "white point 4", .settings = wide},
        {.name = "a grading table (17^3), exposure +0.5", .settings = lut_case, .lut = true},
    }};
    for (const CurveCase& test : curves) {
        check_curve(gpu, test, lut, values, &tally);
    }
    check_identity(gpu, 1.0F, values, &tally);
    check_identity(gpu, vk::kHdrWhitePoint, values, &tally);
    check_skips(gpu, values, &tally);
    check_meter(gpu, values, &tally);
    {
        // (round U0b) the white meter made and run with the meter (no light inputs here: its estimate holds still)
        const vk::WhiteMeterStats white = vk::white_meter_stats();
        tally.check(!white.failed && white.passes > 0 && white.estimated == 0,
                    text::format("(round U0b) the white meter's pipeline made and run with the meter: %llu passes, %llu "
                                 "over light inputs (none in this check)",
                                 static_cast<unsigned long long>(white.passes),
                                 static_cast<unsigned long long>(white.estimated)));
    }
    check_camera(gpu, &tally);
    check_night_key(gpu, &tally);
    check_meter_source(gpu, &tally);
    check_cover_exposure(gpu, &tally);
    check_multisampled(gpu, &tally);
    check_back_buffer(gpu, &tally);
    check_linear_blend(gpu, &tally);
    check_cube_files(&tally);
    check_grey_card(&tally);
    check_white_balance(&tally);
    measure_cost(gpu);
    vk::set_hdr_settings({});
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
    text::print("thug2_vulkan_hdr_check: a %d-bit process\n", static_cast<int>(sizeof(void*)) * kBitsPerByte);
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
        SDL_CreateWindow("thug2 Vulkan HDR check", kWindowWidth, kWindowHeight, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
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
