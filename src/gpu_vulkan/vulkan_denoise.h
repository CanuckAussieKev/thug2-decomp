#pragma once

#include <cstdint>
#include <string_view>

#include "engine/gfx/rt_scene.h"

// NOT ORIGINAL - round DENOISE: the renderer's own real-time denoiser for the path tracer's light (docs/design/vulkan.md
// "Round DENOISE: our own denoiser"). ReSTIR DI and GI (vulkan_restir_di.h, vulkan_restir_gi.h) write their estimate -
// the diffuse light a white diffuser gets (the lamps input) and the specular light over the surface's specular albedo
// (the specular input), both demodulated - into the view's light inputs; DLSS Ray Reconstruction denoises the shaded
// frame when it runs. Without it (upscaler off, FSR, DLSS Super Resolution alone, any GPU) nothing did: the picture was
// grainy. This pass denoises the two inputs where the shading reads them (ViewOrder::kDenoise: after ReSTIR GI, before
// the decals and the shading), so the albedo and the specular term are put back after it - the textures stay sharp.
// Our own implementation of NVIDIA's ReLAX (Kozlowski & Cheblokov, "ReLAX: A Denoiser Tailored to Work with the ReSTIR
// Algorithm", GTC 2021) on SVGF (Schied et al. 2017) with A-SVGF's adaptive history (Schied et al. 2018) - no outside
// code:
//   0. (round DENOISE2) the firefly pass: a pixel's light over RTXDI's boiling bound (10 / kRestirBoilingStrength - 9 =
//      41 x) of the non-zero mean of the same surface's 5 x 5 neighbours is brought down to it - the reservoirs' own
//      boiling filter (restir_boiling) compares a sample with its 8 x 8 group's non-zero mean, which is the sample itself
//      where the group's other reservoirs are empty (a rough lobe's GI rays that met nothing lit): a lone ReSTIR GI sample
//      of a lamp's hot spot 10^3 - 10^4 x the pixel's mean passed it, and the pre-pass spread it to its disc's taps;
//   1. the pre-pass (ReLAX's): each signal blurred over a few pixels of the same surface (a Poisson disc of 8 taps,
//      turned per pixel and frame; plane and normal weights only; the specular's radius shrinking with its lobe) - the
//      reservoirs' correlated samples spread before they are accumulated;
//   2. temporal accumulation: the pixel's point taken back through the last view's camera, or (round DENOISE2) by the
//      view's motion where a draw moved it (the skater: vulkan_motion.h - the depth prepass writes it, and this listener
//      begins the view's motion where no upscaler does) to where it was and its depth then, the last view's four pixels
//      round it that are the same surface (plane within 1 % of the distance, normals within 25 degrees) weighed
//      bilinearly - the specular also from the point behind the mirror its hit distance gives (ReLAX's virtual motion:
//      a reflection moves with what it shows, by the lobe's smoothness); the slow history (up to kDenoiseSlowFrames,
//      the specular's fewer as the camera's parallax outgrows its lobe) and the fast one (kDenoiseFastFrames, with its
//      luminance's second moment) - where they disagree beyond a frame's noise the light changed and the slow one starts
//      again from the fast one (the anti-lag: shared with the front layer - denoise_history_glsl);
//   3. the variance: the fast history's (SVGF's temporal moments); a history shorter than 4 frames (disoccluded) its
//      7 x 7 neighbourhood's on the same surface (SVGF's spatial estimate - ReLAX's history fix: such pixels are
//      blurred wide);
//   4. SVGF's edge-avoiding a-trous wavelet filter: kDenoiseIterations passes of the 3 x 3 B-spline kernel, the taps
//      1, 2, 4, 8, 16 pixels apart, each tap weighed by its plane, its normal (the specular's tighter with its lobe, and
//      only while the taps lie within its lobe's reach) and its luminance against the variance (SVGF's sigma 4, the
//      variance's 3 x 3 Gaussian) - the variance carried through by the squared weights; not recurrent (the histories
//      stay the frames' own averages, as the front layer's).
//   The last pass writes the lamps and specular inputs, and the lamps on the traced albedo (lamps_on - a colour lit
//   already) from the denoised lamps x the surface's albedo.
// The surface each pixel is (its normal, roughness and albedo) comes from ReSTIR GI's output pass, written into this
// pass's guide buffer by its device address (GI's pushed bindings are full): denoise_guide_for_view.
// Chosen by [Graphics] denoiser (gpu_vulkan.h Denoiser): auto - this, and Ray Reconstruction after it where it runs; rr -
// only Ray Reconstruction (without it, none); ours - this, and Ray Reconstruction not made (DLSS Super Resolution alone).
namespace render::vulkan {

struct Backend;

// The slow history's most frames (NRD's ReBLUR: up to 63; the front layer's round STILL history), the fast one's (NRD's
// default fast history), the anti-lag's test in a frame's deviations (round DENOISE2: the fast window's frames share
// ReSTIR's samples - one) - the front layer's too.
inline constexpr float kDenoiseSlowFrames = 64.0F;
inline constexpr float kDenoiseFastFrames = 6.0F;
inline constexpr float kDenoiseAntilagSigmas = 3.0F;
// The a-trous passes (SVGF's 5: a footprint of 63 pixels).
inline constexpr uint32_t kDenoiseIterations = 5;

// The GLSL every denoiser's temporal stage shares (the front layer's light and this pass): DENOISE_FAST_FRAMES,
// DENOISE_ANTILAG_SIGMAS, denoise_luma, accum_words / accum_of (the slow and fast histories packed in an RGBA32UI texel:
// rgb and frames, rgb and the root of the luminance's second moment, halves) and history_step (one frame into both histories, the
// anti-lag's restart).
[[nodiscard]] std::string_view denoise_history_glsl();

void install_denoiser();
void uninstall_denoiser();
// Its pipelines and images destroyed (release_ray_tracing: the device idle). The caller holds the lock.
void release_denoiser(Backend& state);

// (ReSTIR GI's output pass) Where it writes each pixel's surface for the denoiser this frame - a uvec4 a pixel of the
// view's rectangle, row-major: the shading normal (octahedral, snorm 2 x 16), the albedo's square root and the roughness
// (unorm 4 x 8), `stamp` (the row is this frame's), 1 for an object - or address 0: the denoiser doesn't run for this view
// (Ray Reconstruction denoises it, the setting says rr, ray tracing off). The caller holds the lock.
struct DenoiseGuide {
    uint64_t address = 0;
    uint32_t stamp = 0;
};
// (round U1 LAYERS) `layer`: 0 the opaque surfaces', 1 the front layer's (vulkan_front_layer.h) - each its own guides.
[[nodiscard]] DenoiseGuide denoise_guide_for_view(Backend& state, uint32_t width, uint32_t height, uint32_t layer = 0);

// The passes for the view being drawn (the listener's work; the checks call it). False: nothing denoised (no guide this
// frame - ReSTIR GI didn't light the view, or the denoiser isn't chosen). The caller holds the lock.
bool record_denoise_pass(Backend& state, const rt::ViewDrawn& view);
// Its histories started again at the next pass (restart_temporal_state_locked). The caller holds the lock.
void forget_denoise_history_locked();
// (the checks) The denoiser as the upscaler and the setting say (kSettings - the game's), never (kOff: the light inputs
// as ReSTIR wrote them - the checks that measure the light itself), or always (kOn).
enum class DenoiseMode : uint8_t { kSettings, kOff, kOn };
void set_denoise_mode(DenoiseMode mode);

struct DenoiseStats {
    uint64_t passes = 0;
    uint64_t last_frame = 0; // (the frame serial of the last pass)
    uint32_t width = 0;
    uint32_t height = 0;
};
[[nodiscard]] DenoiseStats denoise_stats();
// Which denoiser cleans up the ray-traced light now, for the screenshot sidecar: "DLSS Ray Reconstruction", "ours
// (ReLAX)" or "none".
[[nodiscard]] const char* running_denoiser_name();

} // namespace render::vulkan
