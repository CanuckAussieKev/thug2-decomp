#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "engine/gfx/rt_volume_light.h"
#include "engine/gfx/ui_backend.h"

// NOT ORIGINAL - Vulkan's render::Gpu and render::GpuContext (vulkan_gpu.cpp, vulkan_draws.cpp, vulkan_gpu_context.cpp;
// docs/design/vulkan.md, V6 and V7): the resources - textures in Direct3D 9's formats (BC, the 16-bit ones, P8
// expanded), vertex and index buffers, render targets, depth surfaces (D24S8, else D32S8), system-memory surfaces,
// copies and read-backs, occlusion queries, samplers - and the draws: pipelines from the state block, rendering passes
// inferred from the targets, the frames in flight, the present. app/ installs it with renderer=vulkan. No Vulkan header
// is seen through this one (tools/vulkan_headers.test.ts).
namespace render::vulkan {

// The Vulkan Gpu and its context (made on first use, never destroyed).
Gpu& gpu();
GpuContext& gpu_context();

// The UI backend for the editor's and the new front end's Dear ImGui parts (vulkan_ui_backend.cpp): ImGui's SDL3
// platform backend, its draw lists drawn by this Gpu into the back buffer, its images the Gpu's textures and targets.
UiBackend& ui_backend();

// Whether this machine can draw with the Vulkan Gpu: the loader, and the device the context would pick (`device_index`:
// -1 the best, discrete first) with what the draws need. Asked before the game's window is made.
struct Usable {
    bool usable = false;
    std::string device;  // the device's name (when one was found)
    std::string problem; // why not
    uint32_t vendor_id = 0;   // its PCI vendor (0x10DE NVIDIA...)
    bool ray_queries = false; // ray tracing can be enabled on it ([Graphics] ray_tracing)
    uint32_t device_id = 0;   // (round SETTINGS1) its PCI device id
    bool integrated = false;  // an integrated GPU
    uint64_t memory_mb = 0;   // its largest device-local memory heap, in MiB
};
Usable usable(int device_index);

// Before the context is made: the physical device to use (-1: the best), the folder the shader and pipeline caches are
// kept in (ending in a separator; empty: none kept), and whether to use the Khronos validation layer when it can be
// loaded (its messages go to the log).
struct Choices {
    int device_index = -1;
    std::string cache_folder;
    bool validation = false;
    // the ray-tracing extensions enabled where the device has them - (round LIVELOOK) whatever [Graphics] ray_tracing says
    // where the game could run it, so the look switches live (set_ray_tracing_running)
    bool ray_tracing = false;
    bool crash_markers = true; // (round GD) [debug] gpu_crash_markers: the passes' GPU crash markers recorded
    // (round STUTTER) [debug] cold_shaders: this run's shaders unknown to every cache - the device compiles each pipeline
    // as on the first run after an update of the driver (vulkan_pipeline_count.h); no pipeline cache read or kept
    bool cold_shaders = false;
    // (round OM) [debug] rt_opacity_micromaps: the cut-outs' alpha baked into opacity micromaps where the device has them
    bool opacity_micromaps = true;
    // (round CS) the device made ready for the upscalers this machine has - the 64-bit game (upscalers), an NVIDIA RTX
    // (dlss: Streamline's DLSS features loaded) - so [Graphics] upscaler can change while the game runs
    bool upscalers = false;
    bool dlss = false;
    // (round HITCH2) the game: a tracing key not made yet is made by worker threads and its draw falls back meanwhile
    // (vulkan_pipelines.h). false (the check programs): such a draw waits for its pipeline - their renders are exact.
    bool background_pipelines = false;
};
void configure(const Choices& choices);

// NOT ORIGINAL - (round FASTBOOT) Streamline's device set-up (NGX's start) goes on on a thread of its own after the
// device is made; the game draws its first frames without it and switches over between two frames once it is done
// (vulkan_context.h switch_to_additions). This waits for it and switches now - for a program that needs DLSS, DLSS-G or
// Reflex from its first frame (the check programs). The swapchain is made again before the next frame. False when
// nothing was pending.
bool finish_streamline_set_up();

// NOT ORIGINAL - (round LIVELOOK) [Graphics] ray_tracing put to use, before the device is made and while the game runs:
// on, ray tracing is installed on a device made with it (its structures, its passes, render::rt::ray_tracing() set);
// off, all of it is released - the structures and the passes' images freed, ray_tracing() null - and every part of the
// game draws as on a device without it (the original's look, Classic's). Switched while the game runs: off waits for
// the device to be idle (a short freeze); on installs at once and the next frame records the world and builds its
// structures (the new world's first frame - rt_record.h). Nothing happens on a device made without ray tracing.
void set_ray_tracing_running(bool on);

// NOT ORIGINAL - ray-traced sun shadows (vulkan_rt_shadows.h, docs/design/vulkan.md R4): [Graphics] rt_shadows,
// rt_shadow_rays, rt_shadow_objects (round S: rt_shadow_softness retired - the cone is the light's own disc, rt_daylight.h
// light_radius). Nothing is drawn differently while `on` is
// false, or when ray tracing isn't enabled on the device (Choices::ray_tracing and the device's extensions).
// (lighting round A: one shadow model - the sun's visibility at every lit pixel; rt_shadow_strength, rt_shadow_covered,
// rt_shadow_sky_rays and rt_shadow_match_bake are retired with the old "darken over the bake" model)
struct RtShadowSettings {
    bool on = false;
    unsigned rays = 1;     // rays per pixel (per sample) over the light's disc (1: its centre alone - 16)
    bool objects = false;  // the objects (the skater, peds, vehicles) cast shadows too
    // (changed by the scene's sun: the sun traced toward is rt_scene.h scene_sun - [Graphics] rt_sun_source -, every
    // effect's; rt_shadow_sun is retired)
};
void set_rt_shadow_settings(const RtShadowSettings& settings);
[[nodiscard]] RtShadowSettings rt_shadow_settings();

// NOT ORIGINAL - ray-traced ambient occlusion (vulkan_rt_effects.h, docs/design/vulkan.md R5): [Graphics] rt_ao,
// rt_ao_rays, rt_ao_denoise. Nothing is drawn differently while `on` is false, or when ray tracing isn't enabled on the
// device. (Round O: the occlusion is a visibility of the indirect light alone - no strength, no per-class factor
// (rt_ao_strength, rt_ao_characters retired); its reach is what the light field's probes don't resolve - one cell,
// the retired light field's cell (rt_ao_radius retired): an occluder farther than that is in the probe's
// light already, through the store's traced sky.)
inline constexpr float kRtAoRadius = 128.0F; // (world units)
struct RtAoSettings {
    bool on = false;
    float radius = kRtAoRadius; // how far a ray looks for an occluder (the game's: kRtAoRadius; the checks' own scenes)
    unsigned rays = 4;          // rays per pixel each frame (1 - 16)
    bool denoise = true;        // the temporal and spatial filters (off: each frame's rays as they are)
};
void set_rt_ao_settings(const RtAoSettings& settings);
[[nodiscard]] RtAoSettings rt_ao_settings();

// NOT ORIGINAL - one-bounce ray-traced indirect light (vulkan_rt_effects.h, docs/design/vulkan.md "Global illumination"):
// [Graphics] rt_gi, rt_gi_rays, rt_gi_distance, rt_gi_denoise. Nothing is drawn differently while `on` is false, or
// when ray tracing isn't enabled on the device. (Round O: the bounce is added whole - rt_gi_strength retired -, and
// only where the light store doesn't light: while the level has a light field the world's and the objects' bounce is
// the store's - one owner.)
inline constexpr float kRtGiDistance = 600.0F; // (rt_gi_distance's default: world units)
// (round LD2: a view lit per surface takes its indirect light from ReSTIR GI - vulkan_restir_gi.h; the passes tier and
// [Graphics] indirect_light are gone. `on` is rt_gi's own pass, for the views not lit per surface.)
struct RtGiSettings {
    bool on = false;
    float distance = kRtGiDistance; // how far a ray looks for a surface to bounce from (1 - 5000 world units)
    unsigned rays = 2;              // rays per pixel each frame (1 - 16)
    bool denoise = true;            // the temporal and spatial filters (off: each frame's rays as they are)
};
void set_rt_gi_settings(const RtGiSettings& settings);
[[nodiscard]] RtGiSettings rt_gi_settings();
// (the passes') The settings while the backend's lock is held.
[[nodiscard]] const RtGiSettings& rt_gi_settings_locked();

// NOT ORIGINAL - the night lighting: lamps, glows and lit windows as ray-traced lights (vulkan_rt_lights.h): [Graphics]
// rt_lights, rt_lights_strength, rt_lights_shadowed, rt_lights_max, rt_lights_emissive. Nothing is
// drawn differently while `on` is false, or when ray tracing isn't enabled on the device.
// (round LD2: a view lit per surface takes the lamps' and the emitting surfaces' direct light from ReSTIR DI -
// vulkan_restir_di.h; the passes tier and [Graphics] direct_light are gone; elsewhere the lamps pass.)
inline constexpr float kRtLightsStrength = 1.0F; // (rt_lights_strength's default: each lamp's own brightness - its light falls off as a pool, rt_lights.h light_falloff)
struct RtLightSettings {
    bool on = false;
    // (added for the lamps at night) rt_lights=auto (the default): the pass is set up and each lamp lights while it is
    // on - (lighting round A3) by its own daylight (rt_lights.h lamp_on: its switch against the open sky now, the clock's
    // or the level's own time's; indoors always); `on` true with it
    bool automatic = false;
    float strength = kRtLightsStrength; // how much of the lights' light is added (0 - 8)
    unsigned shadowed = 4;              // the brightest lights at a pixel traced for shadows (1 - 8)
    unsigned max_lights = 64;           // lights a view at most (1 - 256), the most important
    float emissive = 1.0F;              // x the emitters' (glows, self-lit surfaces) intensity (0: none)
    bool log = false;                   // ([debug] rt_lights_log) the view's lights logged every 600th pass
};
void set_rt_light_settings(const RtLightSettings& settings);
[[nodiscard]] RtLightSettings rt_light_settings();
// (the passes') The settings while the backend's lock is held.
[[nodiscard]] const RtLightSettings& rt_light_settings_locked();

// NOT ORIGINAL - ray-traced reflections (vulkan_rt_reflections.h, docs/design/vulkan.md R5): [Graphics] rt_reflections.
// Nothing is drawn differently while `on` is false, when ray tracing isn't enabled on the device, or where no surface is
// reflective. How much a surface reflects is its material's (the one light model's E - engine/gfx/rt_brdf.h, the
// material table): rt_reflection_strength, rt_reflection_fresnel, rt_glass_roughness and rt_reflection_surfaces are
// retired (the settings model says why).
struct RtReflectionSettings {
    bool on = false;
};
void set_rt_reflection_settings(const RtReflectionSettings& settings);
[[nodiscard]] RtReflectionSettings rt_reflection_settings();

// NOT ORIGINAL - the linear frame, its exposure, tone mapping and colour grading (vulkan_hdr.h, docs/design/vulkan.md
// "HDR" and "A linear, scene-referred frame"): [Graphics] rt_exposure, rt_exposure_adapt, rt_local_exposure, rt_white_balance, rt_tonemap,
// rt_saturation, rt_contrast, rt_white_point, rt_grade_lut. Independent of ray tracing. `on` (the game: always - round F; rt_hdr
// retired): the world is drawn into 16-bit float targets in linear light and brought to the display's 0 - 1 by one
// pass before the 2D; false (a check's): the 8-bit display-referred frame, nothing changed. Read when the device is made
// (`on`; the rest any time).
inline constexpr float kHdrWhitePoint = 1.25F; // (rt_white_point's default)
inline constexpr float kHdrExposureAdapt = 1.0F; // (rt_exposure_adapt's default: on - round S, the eye)
inline constexpr unsigned kHdrToneCurve = 2;     // (rt_tonemap's default - round EX: ACES)
struct HdrSettings {
    bool on = false;
    float exposure = 0.0F;   // stops (0: 1x; +1: twice the light)
    unsigned tonemap = kHdrToneCurve; // 0: the colours as drawn, a soft shoulder from just below 1 to the white point;
                                      // 1: ACES (Narkowicz's fit), scaled to show the white point as white;
                                      // 2: ACES (its reference rendering and sRGB output transforms, Hill's fit)
    float saturation = 1.0F; // 1: unchanged; 0: grey; above 1: more
    float contrast = 1.0F;   // 1: unchanged; a power around mid-grey (0.5)
    float white_point = kHdrWhitePoint; // the value (1 - 8) shown as white; 1: everything above 1 clipped
    // (added by the low sun's glare; round S) the metering: above 0 the eye adapts to the view (vulkan_hdr.h: its key
    // law, down to the scotopic floor) and sees by its rods in the dark; 0: off - a fixed exposure
    float exposure_adapt = kHdrExposureAdapt;
    // (round EX) local exposure (vulkan_hdr.h "Local exposure"): the view's large-scale contrast compressed about the
    // camera's middle grey through a bilateral grid, so lit and dark parts each keep their detail; false: off
    bool local_exposure = true;
    // (round U0b LIGHT COLOUR) the camera's auto white balance (vulkan_hdr.h, engine/gfx/rt_white_balance.h): balanced to
    // the light falling on the visible surfaces, along the Planckian locus; false: a fixed daylight (D65) white
    bool white_balance = true;
    std::string grade_lut;  // a 3D LUT (.cube) applied last; empty: none (a path, as given)
};
void set_hdr_settings(const HdrSettings& settings);
[[nodiscard]] HdrSettings hdr_settings();
// NOT ORIGINAL - volumetric fog and light shafts (vulkan_rt_fog.h, docs/design/vulkan.md "Volumetric fog"): [Graphics]
// rt_fog, rt_fog_air (the weather - engine/gfx/rt_sky.h), rt_fog_quality, rt_fog_density, rt_fog_height, rt_fog_steps,
// rt_fog_mode, rt_fog_haze, rt_fog_god_rays. Nothing is drawn differently while
// `on` is false, or when ray tracing isn't enabled on the device. (Retired by the physical air: rt_fog_strength - a
// multiplier on the air's light -, rt_fog_anisotropy - the phase is the aerosol's -, rt_fog_haze_density and
// rt_fog_haze_height - the haze is the weather's aerosol.)
inline constexpr unsigned kRtFogSteps = 64;     // (rt_fog_quality 1's froxel slices)
// rt_fog_quality 0 / 1 / 2 (round FOG - the froxel grid, vulkan_rt_fog.h): its slices, the light list's candidates a
// sample, a froxel column's side in pixels (about 160 x 90 x 64 at 2560 x 1440 at Medium) and the samples a froxel takes
// a frame
inline constexpr std::array<unsigned, 3> kRtFogQualitySteps{48, 64, 64};
inline constexpr std::array<unsigned, 3> kRtFogQualityLamps{2, 4, 8}; // (round WF: the light list's candidates)
inline constexpr std::array<unsigned, 3> kRtFogQualityScale{16, 16, 12};
inline constexpr unsigned kRtFogScale = 16;    // (rt_fog_quality 1's scale)
// (round BUDGET) 1 / 2 / 2 a frame (were 2 / 4 / 6; one at Medium left the check's shadow of a bar in a beam 1.8 texels
// off its width, 2: 0.9), the froxels' history longer to match (vulkan_rt_fog.h
// kFogMaxHistory): a froxel's light averages about as many samples, over more frames - UE's and Frostbite's budget (one
// sample a froxel a frame, the temporal history doing the rest)
inline constexpr std::array<unsigned, 3> kRtFogQualitySamples{1, 2, 2};
inline constexpr unsigned kRtFogSamples = 2; // (rt_fog_quality 1's)
// (added by the distinct shafts) the air's sun map's side (texels - rt_volume_light.h air_map_half) at rt_fog_quality
// 0 / 1 / 2
inline constexpr std::array<unsigned, 3> kRtFogQualityMap{512, 1024, 1536};
inline constexpr unsigned kRtFogMap = 1024; // (rt_fog_quality 1's)
enum class RtFogMode : uint8_t {
    kReplace = 0, // the level's own fog replaced by the volumetric one (its colour and distances; shadowed by the world)
    kShafts = 1,  // the level's own fog kept, only the sunlit shafts' light added over it
};
struct RtFogSettings {
    bool on = false;
    float density = 1.0F;                 // x the level's fog thickness (1: as thick as the game's; 0 - 8)
    float height = 0.0F;                  // world units over which the fog thins by e above the camera (0: even)
    unsigned steps = kRtFogSteps;         // (round FOG) the froxel grid's slices (16 - 128, whole rows of 8)
    // (round WF) the light list's candidates each froxel sample resamples its local lights from (0: no lamps or
    // emitters in the air; 0 - 8 - vulkan_rt_fog.h kFogMostCandidates)
    unsigned lamps = 4;
    RtFogMode mode = RtFogMode::kReplace;
    // a level without fog gets the atmosphere's air (rt_fog_haze; 0: nothing there): with the sky model (rt_sky_model=1)
    // the aerial perspective - the weather's aerosol and the air, the sky's own coefficients
    bool haze = true;
    // (changed by the physical air) the weather (rt_fog_air, Options "Air": clear, hazy, misty - a visibility; rt_sky.h
    // Weather - the sky's aerosol too), and (round FOG) a froxel column's side in pixels (rt_fog_quality's; 2 - 32)
    render::rt::Weather weather = render::rt::Weather::kClear;
    unsigned scale = kRtFogScale;
    unsigned samples = kRtFogSamples; // (round FOG) the points a froxel takes a frame (rt_fog_quality's; 1 - 16)
    unsigned map = kRtFogMap; // (added by the distinct shafts) the air's sun map's side (rt_fog_quality's; 64 - 2048)
    // (added by the physical air) the air's sun map used at all - how the near air's visibility is sampled, not what it
    // is: the checks judge the froxels' integral against exact visibility without it
    bool air_map = true;
    // (added by the god rays - rt_volume_light.h god_ray_peak) the forward peak's shadows resolved at the screen's
    // resolution (rt_fog_god_rays, Options "God rays": on / off - off: the froxels keep the whole phase)
    bool god_rays = true;
};
void set_rt_fog_settings(const RtFogSettings& settings);
[[nodiscard]] RtFogSettings rt_fog_settings();

// NOT ORIGINAL - the sun, its glare and the bloom (vulkan_rt_sun.h, vulkan_rt_sky.h; docs/design/vulkan.md "The sun,
// its glare and the sky"): [Graphics] rt_sun, rt_bloom, rt_sky_model, rt_lens_dirt. Nothing is drawn
// differently while all are off. The sun's parts need a sun - where the game shows one, else the level's baked one (ray
// tracing enabled); the glare needs neither. (The screen-space rays, rt_shafts, were retired by the volumetric light:
// the fog pass's shafts are the one light in the air. Retired by the physical air: rt_sun_size - the disc is the real
// sun's size -, rt_bloom_strength - the glare is the eye's -, rt_sun_colour - the sun's colour is the atmosphere's.)
struct RtSunSettings {
    bool sun = false;          // the sun's disc drawn, the original's sun sprite and lens flare hidden
    bool bloom = false;        // the eye's glare: the frame's light spread (energy-conserving, a mip chain)
    bool sky_model = false;    // the sky model's colours used by the fog (aerial perspective) and the bounce light
    bool lens_dirt = false;    // a faint dirt on the lens lit by the bloom (procedural)
};
void set_rt_sun_settings(const RtSunSettings& settings);
[[nodiscard]] RtSunSettings rt_sun_settings();

// NOT ORIGINAL - a modern sky (vulkan_rt_sky_pass.h, docs/design/vulkan.md "The sky"): [Graphics] rt_sky,
// rt_clouds, rt_cloud_coverage, rt_cloud_quality, rt_cloud_shadows (round W: the clouds drift with the one wind - wind.h). Nothing is drawn
// differently while `on` is false: the level's own sky dome as always. No ray tracing needed (the drawn sun comes from
// the game; with ray tracing the baked sun is the fallback).
inline constexpr float kRtCloudCoverageAuto = -1.0F;
struct RtSkySettings {
    bool on = false;
    bool clouds = false;           // volumetric clouds in the sky
    float coverage = kRtCloudCoverageAuto; // 0 - 1, or auto (negative): the weather's (rt_clouds.h)
    unsigned quality = 1;          // 0: quarter resolution, 32 steps; 1: half, 48; 2: full, 96
    bool cloud_shadows = false;    // the clouds' shadows on the level (darkening, not ray traced)
};
void set_rt_sky_settings(const RtSkySettings& settings);
[[nodiscard]] RtSkySettings rt_sky_settings();
// NOT ORIGINAL - upscaling (vulkan_upscale.h, docs/design/vulkan.md "Upscaling"): [Graphics] upscaler,
// upscale_quality, ray_reconstruction, upscale_sharpness. The world drawn at a lower resolution (jittered, with motion
// vectors) and brought up to the window's by NVIDIA DLSS (Streamline) or AMD FSR before the 2D; kOff (the default):
// nothing changes. The libraries are fetched at build time (64-bit builds) and loaded at run time from beside the exe:
// without them, or on a device they don't run on, the setting falls back (dlss to fsr, fsr to off), logged. Read
// when the device is made. Multisampling is off while upscaling (the world's target must have one sample).
enum class Upscaler : uint8_t { kOff, kDlss, kFsr, kAuto };
enum class UpscaleQuality : uint8_t {
    kNative,      // dlaa: 100% - anti-aliasing alone (DLAA / FSR native AA)
    kQuality,     // 67%
    kBalanced,    // 58%
    kPerformance, // 50%
    kUltra,       // ultra performance: 33%
};
// NOT ORIGINAL - (round DENOISE) [Graphics] denoiser: what cleans up the path tracer's light (vulkan_denoise.h; the
// rule is its denoiser_takes_layer). kAuto: (round RR1) DLSS Ray Reconstruction where it denoises the view - ReSTIR's
// light goes to it as ReSTIR wrote it, ours doesn't run in front of it - and our own denoiser wherever it doesn't (the
// upscaler off, FSR, DLSS without Ray Reconstruction, Ray Reconstruction not there / not started / failed, a view it
// isn't given: a split view, a picture); kRr: only Ray Reconstruction (without it the light goes undenoised); kOurs:
// ours always - Ray Reconstruction isn't made (DLSS Super Resolution alone). The front layer's light is ours under
// each. (Rounds DENOISE2 - REMASTER4 ran ours and then Ray Reconstruction under auto, for Ray Reconstruction's slow
// blotches in a still; what was measured when that was taken back is in vulkan_denoise.h, and ReSTIR DI's history
// follows who denoises the layer - vulkan_restir_di.h restir_di_history.)
enum class Denoiser : uint8_t { kAuto, kRr, kOurs };
struct UpscaleSettings {
    Upscaler upscaler = Upscaler::kOff;
    UpscaleQuality quality = UpscaleQuality::kQuality;
    bool ray_reconstruction = false; // DLSS Ray Reconstruction denoises the ray-traced effects (NVIDIA, dlss)
    Denoiser denoiser = Denoiser::kAuto; // (round DENOISE)
    float sharpness = 0.0F;          // 0 - 1 (FSR's sharpening pass; 0: none)
    unsigned fsr_major = 0;          // fsr_version: 0 the newest the device runs (FSR 4 where it can), 3: FSR 3.1
};
void set_upscale_settings(const UpscaleSettings& settings);
[[nodiscard]] UpscaleSettings upscale_settings();
// Which provider runs ("DLSS" / "FSR"...; null: none yet / none - the fallbacks may differ from the ini's request).
[[nodiscard]] const char* upscale_provider_name();
// The share of the output's width and height a quality draws (1, 0.667, 0.588, 0.5, 0.333).
[[nodiscard]] float upscale_ratio(UpscaleQuality quality);
// Parsed from the ini's words (off / dlss / fsr / auto; dlaa / native / quality / balanced / performance / ultra);
// false: not one of them.
bool parse_upscaler(const std::string& text, Upscaler* upscaler);
bool parse_upscale_quality(const std::string& text, UpscaleQuality* quality);
// (round DENOISE) auto / rr / ours; false: not one of them.
bool parse_denoiser(const std::string& text, Denoiser* denoiser);
// NOT ORIGINAL - frame generation and low latency (vulkan_framegen.h, docs/design/vulkan.md "Frame generation"):
// [Graphics] frame_generation, frame_generation_provider, reflex. Frames made between the drawn ones from their motion
// vectors and depth (the upscaler's - frame generation turns it on at native resolution when upscaler=off) by NVIDIA
// DLSS Frame Generation (Streamline's DLSS-G, with Reflex; 2x - 4x where the device and driver allow) or AMD FSR 3 frame
// generation (2x), the 2D kept out of the made frames. kOff (the default): nothing of either is loaded or made, and every
// frame is as before. Read at start-up (the swap chain and the device's queues are made for it).
enum class FrameGeneration : uint8_t { kOff, k2x, k3x, k4x };
enum class FrameGenSource : uint8_t { kAuto, kDlss, kFsr }; // auto: DLSS-G where it runs, else FSR
enum class Reflex : uint8_t { kOff, kOn, kBoost };          // NVIDIA Reflex low latency (always on with DLSS-G)
struct FrameGenSettings {
    FrameGeneration mode = FrameGeneration::kOff;
    FrameGenSource source = FrameGenSource::kAuto;
    Reflex reflex = Reflex::kOff;
};
void set_frame_generation_settings(const FrameGenSettings& settings);
[[nodiscard]] FrameGenSettings frame_generation_settings();
// The frames shown for each drawn one a mode asks for (1 - 4).
[[nodiscard]] uint32_t frame_generation_multiplier(FrameGeneration mode);
// Parsed from the ini's words (off / 2x / 3x / 4x - also 0 and 2 - 4; auto / dlss / fsr; off / on / boost - also 0 - 2);
// false: not one of them.
bool parse_frame_generation(const std::string& text, FrameGeneration* mode);
bool parse_frame_generation_source(const std::string& text, FrameGenSource* source);
bool parse_reflex(const std::string& text, Reflex* reflex);
// What frame generation did so far (the checks', the log's): which provider runs ("DLSS-G" / "FSR"; null: none), at
// what multiplier, its features made and released, the frames it was on for, and the frames the display was handed
// (drawn and made) as the provider reports them.
struct FrameGenCounts {
    const char* provider = nullptr;
    uint32_t multiplier = 1;
    uint64_t features_made = 0;
    uint64_t features_released = 0;
    uint64_t frames_on = 0;
    uint64_t frames_off = 0;
    uint64_t frames_shown = 0;
    uint64_t resets = 0;
    bool reflex = false; // Reflex low latency is on
};
[[nodiscard]] FrameGenCounts frame_generation_counts();
// NOT ORIGINAL - per-pixel lighting and surface maps (vulkan_surface.h; docs/design/vulkan.md "Per-pixel lighting and
// surface maps", "One light model"): [Graphics] rt_pbr, rt_pbr_objects. Off: no map is read and every shader is as
// before. No ray tracing needed. (Round M: the light model is engine/gfx/rt_brdf.h's and every material value the
// material table's - rt_material_table.h; the strengths rt_pbr_specular, rt_pbr_normal_strength, rt_relief_strength,
// rt_characters_skin / _cloth / _hair are retired, and the bake's relighting by luma thresholds is gone.)
inline constexpr float kRtReliefFadeStart = 0.5F; // (the map's level of detail - log2 texels a pixel - where relief fades)
inline constexpr float kRtReliefFadeEnd = 2.5F;   // (... and where it is gone: its shift is under a pixel there)
struct RtPbrSettings {
    bool on = false;
    bool objects = true; // rt_pbr_objects: objects lit by lights per pixel too
    // (added by surface relief - vulkan_surface.h "Relief"; docs/design/vulkan.md "Surface relief") [Graphics] rt_relief:
    // parallax occlusion mapping on the surface-mapped draws whose material has relief (brick, stone, gravel, tiles,
    // wood...), as deep as the material's relief (rt_material_table.h). The rest: the fade by the map's level of detail
    // (sampling: the shift under a pixel).
    bool relief = false;
    float relief_fade_start = kRtReliefFadeStart;
    float relief_fade_end = kRtReliefFadeEnd;
    // (added for the characters - [Graphics] rt_characters; vulkan_surface.h "Characters"; docs/design/vulkan.md
    // "Characters") the character models' surface maps used (tools/pbr_maps --models: the skaters', CAS parts', peds'
    // textures as skin, cloth, denim, leather, rubber, hair) and shaded as their materials (round M: skin's diffusion,
    // cloth's sheen, hair's fibres - the material table's values). Off: the models' maps aren't used.
    bool characters = false;
};
void set_rt_pbr_settings(const RtPbrSettings& settings);
[[nodiscard]] RtPbrSettings rt_pbr_settings();
// NOT ORIGINAL - detail materials (vulkan_detail.h; docs/design/vulkan.md "Detail materials"): [Graphics] rt_detail,
// rt_detail_strength. They act on the draws rt_pbr lights with a surface map (nothing without rt_pbr). rt_detail reads
// the detail-material library (thug2-decomp-materials.t2dm, made by tools/detail_materials). Off: every shader is as
// before. (The draw-time de-lighting, rt_delight, is retired.)
inline constexpr float kRtDetailFadeStart = 0.5F; // (the detail's level of detail - log2 texels a pixel - where it fades)
inline constexpr float kRtDetailFadeEnd = 3.0F;   // (... and where it is gone)
struct RtDetailSettings {
    bool on = false;          // rt_detail: the detail layer and the kinds' real materials
    float strength = 1.0F;    // rt_detail_strength: the detail layer's strength (0 - 2)
    float fade_start = kRtDetailFadeStart;
    float fade_end = kRtDetailFadeEnd;
};
void set_rt_detail_settings(const RtDetailSettings& settings);
[[nodiscard]] RtDetailSettings rt_detail_settings();
// NOT ORIGINAL - an art style (vulkan_style.h; docs/design/vulkan.md "Art style"): [Graphics] rt_style and its
// rt_style_* knobs - all put to use at once. A post-process over each viewport's world after the tone mapping and the
// upscaler, before the 2D. off (the default): nothing changes. No ray tracing or HDR needed.
// rt_style's names, in this order (their numbers: the old 0 / 1 still read as off / toon). cel is no post-process: it
// is cel shading, the rendering mode (engine/gfx/rt_cel.h - app/renderer_choice.cpp turns it on with this value).
enum class ArtStyle : uint8_t {
    kOff = 0,
    kToon = 1,        // flat paint, soft shade bands, dark tinted ink (vulkan_style.cpp)
    kCel = 2,         // cel shading: the light in bands where it is worked out, ink round objects (vulkan_cel.h)
    kComic = 3,       // a skate-zine comic: bold black ink, halftone dots, posterized fills (vulkan_style_looks.cpp)
    kSketch = 4,      // pencil on paper: cross-hatching by darkness, graphite lines, paper grain (vulkan_style_looks.cpp)
    kVhs = 5,         // a 90s camcorder tape: fisheye, colour bleed, wobble, REC (vulkan_style_vhs.cpp)
    kRetro = 6,       // a 32-bit console: snapped vertices, warped textures, few colours (vulkan_style_retro.cpp)
    kWatercolour = 7, // a wash painting on paper (vulkan_style_watercolour.cpp)
    kNoir = 8,        // a high-contrast duotone, film grain, a vignette (vulkan_style_looks.cpp)
    kThermal = 9,     // a false-colour heat camera (vulkan_style_looks.cpp)
    // (added by the fisheye lens - vulkan_fisheye.h: the camera widened and the picture through a 90s fisheye adapter,
    // the camera effects' pass at rt::ViewOrder::kLens; its knobs rt_fisheye_strength, _vignette, _circle are
    // CameraFxSettings')
    kFisheye = 10,    // the lens alone: no style pass
    kFisheyeVhs = 11, // the lens and the vhs style's pass - without the vhs' own barrel (rt_style_vhs_fisheye): the lens replaces it
};
inline constexpr unsigned kArtStyleCount = 12;
// Whether a style is a post-process of its own (vulkan_style.h's pass): every one but off, cel and fisheye.
[[nodiscard]] constexpr bool style_has_pass(ArtStyle style)
{
    return style != ArtStyle::kOff && style != ArtStyle::kCel && style != ArtStyle::kFisheye;
}
// Whether a style draws through the fisheye lens (vulkan_fisheye.h): fisheye and fisheye_vhs.
[[nodiscard]] constexpr bool style_has_lens(ArtStyle style) { return style == ArtStyle::kFisheye || style == ArtStyle::kFisheyeVhs; }
// "off", "toon", "comic", ... (an unknown value: "off").
[[nodiscard]] const char* art_style_name(ArtStyle style);
// A name (any case) or the old numbers 0 / 1; false (the style untouched) when the text is neither.
bool parse_art_style(const std::string& text, ArtStyle* style);

inline constexpr float kStyleSmooth = 4.0F;      // (rt_style_smooth's default)
inline constexpr float kStyleBands = 5.0F;       // (rt_style_bands')
inline constexpr float kStyleSaturation = 1.15F; // (rt_style_saturation's)
inline constexpr float kStyleHalftone = 5.0F;    // (rt_style_comic_halftone's)
inline constexpr float kStyleHatch = 5.0F;       // (rt_style_sketch_hatch's)
inline constexpr float kStyleWash = 0.35F;       // (rt_style_sketch_wash's)
inline constexpr float kStylePaper = 0.5F;       // (rt_style_paper's)
inline constexpr float kStyleGrain = 0.5F;       // (rt_style_grain's)
inline constexpr float kStyleVignette = 0.5F;    // (rt_style_vignette's)
inline constexpr float kStyleContrast = 1.8F;    // (rt_style_noir_contrast's)
inline constexpr float kStyleFocus = 0.6F;       // (rt_style_thermal_focus')
inline constexpr std::array<float, 3> kStyleNoirDark{0.0F, 0.0F, 0.0F};       // (rt_style_noir_dark's: black)
inline constexpr std::array<float, 3> kStyleNoirLight{0.95F, 0.92F, 0.84F};   // (rt_style_noir_light's: warm paper)
struct StyleSettings {
    ArtStyle style = ArtStyle::kOff;
    float strength = 1.0F;               // the filtered picture over the original (0 - 1)
    float smooth = kStyleSmooth;         // the painterly smoothing's radius in pixels of a 720-line picture (0: none - 16)
    float bands = kStyleBands;           // lightness bands (0: none - 16)
    float outlines = 1.0F;               // the outlines' strength (0: none - 1)
    float outline_width = 1.0F;          // in pixels of a 720-line picture (0 - 4)
    float saturation = kStyleSaturation; // the colours' chroma x this (0 - 2)
    // (added by comic, sketch, noir and thermal - vulkan_style_looks.h)
    float halftone = kStyleHalftone;     // comic: the halftone screen's dot spacing in 720-line pixels (0: none - 16)
    float hatch = kStyleHatch;           // sketch: the hatching strokes' spacing in 720-line pixels (2 - 16)
    float wash = kStyleWash;             // sketch: the colour wash under the pencil (0: grey - 1)
    float paper = kStylePaper;           // comic, sketch: the paper's tint and grain (0: none - 1)
    float grain = kStyleGrain;           // noir: film grain; thermal: sensor noise; sketch, comic: paper fibre (0 - 1)
    float vignette = kStyleVignette;     // noir, thermal: the corners darkened (0 - 1)
    float contrast = kStyleContrast;     // noir: the tone curve's steepness (0.5 - 4)
    float focus = kStyleFocus;           // thermal: how much warmer things standing out in front glow (0 - 1)
    std::array<float, 3> noir_dark = kStyleNoirDark;   // noir's shadow colour (r, g, b 0 - 1)
    std::array<float, 3> noir_light = kStyleNoirLight; // ... and highlight colour
};
void set_style_settings(const StyleSettings& settings);
[[nodiscard]] StyleSettings style_settings();
// NOT ORIGINAL - grass (vulkan_grass.h; docs/design/vulkan.md "Grass"): [Graphics] grass, grass_density, grass_height -
// all put to use at once (grass_distance retired, round CULL2: drawn as far as it is seen, thinned with the distance). Blades on the ground where the level's collision says grass, drawn after the
// opaque world and the ray-traced effects (each blade takes the shaded ground at its root). `on` false (the default): nothing is gathered or
// drawn. No ray tracing needed.
struct GrassSettings {
    bool on = false;
    float density = 1.0F;              // x the blades a square metre (0.25 - 4)
    float height = 1.0F;               // x the blades' height (0.25 - 3)
};
void set_grass_settings(const GrassSettings& settings);
[[nodiscard]] GrassSettings grass_settings();
// NOT ORIGINAL - snow (vulkan_snow.h; docs/design/vulkan.md "Snow"): [Graphics] snow, snow_depth, snow_trail_quality,
// snowfall - all put to use at once. A layer of snow over every outdoor level's open ground that the skaters, peds and
// vehicles part, its spray, snow falling. `on` false (the default): nothing is gathered or drawn. No ray tracing needed.
struct SnowSettings {
    bool on = false;
    float depth = 8.0F; // world units (inches) of snow: 1 - 24 (snow::kLeastDepth - kMostDepth)
    int quality = 2;    // the trails' detail: 1 - 3
    bool falling = true;
};
void set_snow_settings(const SnowSettings& settings);
[[nodiscard]] SnowSettings snow_settings();
// NOT ORIGINAL - rain (vulkan_rain.h; docs/design/vulkan.md "Rain"): [Graphics] rain - the rate in mm of water an hour
// (engine/gfx/rain.h: everything else - the drops, their speed, the wind's slant, the air's extinction, the overcast, the
// water on the ground - follows from it). 0 (the default): nothing is drawn. Where the rain reaches needs ray tracing
// (vulkan_precip.h); without it, it reaches everywhere.
struct RainSettings {
    float rate = 0.0F; // mm/h: 0 - 150
};
void set_rain_settings(const RainSettings& settings);
[[nodiscard]] RainSettings rain_settings();
// NOT ORIGINAL - paint trails (vulkan_paint.h; docs/design/vulkan.md "Paint trails"): [Graphics] paint_trails,
// paint_trail_scale, paint_trail_colour - all put to use at once. Every skater's board leaves a line of paint in its
// colour, widening and splattering with its combo, kept for the level session. `on` false (the default): nothing is
// stamped or drawn. No ray tracing needed.
struct PaintSettings {
    bool on = false;
    float scale = 1.0F;  // the lines' width and the splatter's reach: 0.5 - 2
    uint32_t colour = 0; // 0xRRGGBB for this machine's first player; 0: its slot's colour
};
void set_paint_settings(const PaintSettings& settings);
[[nodiscard]] PaintSettings paint_settings();
// NOT ORIGINAL - decals and clutter (vulkan_scatter.h; docs/design/vulkan.md "Decals and clutter"): [Graphics] rt_decals,
// rt_decals_density, clutter, clutter_density - all put to use at once. Marks (cracks, stains, oil, tyre marks, gum, wet
// patches, grime) and small props (leaves, litter, weeds, pebbles) over the level's surfaces, read from its collision and
// kept off its skate lines. Both off (the default): nothing is gathered or drawn. No ray tracing needed.
struct ScatterSettings {
    bool decals = false;
    float decal_density = 1.0F;   // x the decals a square metre (0.25 - 4)
    bool clutter = false;
    float clutter_density = 1.0F; // x the items (0.25 - 4)
};
void set_scatter_settings(const ScatterSettings& settings);
[[nodiscard]] ScatterSettings scatter_settings();
// NOT ORIGINAL - water shading (vulkan_water.h; docs/design/vulkan.md "Water"): [Graphics] rt_water, rt_wind (the
// weather's, engine/gfx/wind.h), rt_water_clarity, rt_water_foam, rt_water_tint, rt_water_geometry. The game's
// water surfaces (the moving materials render_pc marks - engine/gfx/water_surfaces.h - where they face up) drawn with
// waves (with rt_water_geometry, its surface moved by them too), a reflection,
// refraction, colour by depth, shoreline foam and the sun's glitter. on false (the default): every draw as before. No
// ray tracing needed (with it, the baked sun lights the glitter); Direct3D 9 ignores it.
inline constexpr std::array<float, 3> kWaterTint{0.2F, 0.45F, 0.5F}; // (a set tint's default: a harbour's green-blue)
struct WaterSettings {
    bool on = false;
    float clarity = 1.0F; // x how far one sees into the level's water (0: opaque - 4)
    float foam = 1.0F;    // the shoreline foam (0: none - 2)
    bool tint_auto = true;              // rt_water_tint=auto: the water's own colour as the game draws it
    std::array<float, 3> tint = kWaterTint; // rt_water_tint=r,g,b (0 - 1)
    bool debug_view = false;        // [debug] rt_water_view=1: where the reflection was found, in colours
    // rt_water_geometry=1 (the default): the water's surface moved by its swell - its meshes split into a grid as a level
    // loads (render_pc/water_geometry.h; a level loaded while this or rt_water was off stays flat until it loads again)
    bool geometry = true;
};
void set_water_settings(const WaterSettings& settings);
[[nodiscard]] WaterSettings water_settings();
// NOT ORIGINAL - the camera effects (vulkan_camera_fx.h; docs/design/vulkan.md "Camera effects"): [Graphics]
// rt_motion_blur, rt_motion_blur_strength, rt_dof, rt_dof_strength, rt_grade, rt_grade_strength, rt_grade_vignette,
// rt_grade_grain, rt_grade_levels, the fisheye lens' knobs (vulkan_fisheye.h) - all put to use at once.
// Post-processes over each viewport's world: motion blur and depth of field after the upscaler, the fisheye lens after
// them (on with the art styles fisheye and fisheye_vhs - StyleSettings, style_has_lens), the grade after the art style,
// all before the 2D. Everything off (the default): nothing changes - no pass, no motion vectors, the camera's field of
// view as the game sets it. No ray tracing or HDR needed.
// rt_grade's looks (tables made here from formulas, no files): neutral changes no colour (the vignette and grain only),
// level the look rt_grade_levels names for the level being played (neutral when it names none).
enum class GradeLook : uint8_t {
    kOff = 0,
    kNeutral = 1,
    kWarm = 2,        // late afternoon sun: warm highlights, a touch of gold
    kCool = 3,        // overcast morning: blue-green shadows, cooler whites
    kFilmic = 4,      // a film print: a soft S curve, rich mid-tones, quieter highlights
    kBleach = 5,      // bleach bypass: silvery, low saturation, hard contrast
    kSkateVideo = 6,  // a 2000s skate video: punchy colour, deep blacks, teal shadows and warm skin
    kLevel = 7,       // the level's own (rt_grade_levels)
};
inline constexpr unsigned kGradeLookCount = 8;
// "off", "neutral", ... "skate_video", "level" (an unknown value: "off").
[[nodiscard]] const char* grade_look_name(GradeLook look);
// A name (any case; "skate video" and "skatevideo" read as skate_video); false (untouched) when it is none.
bool parse_grade_look(const std::string& text, GradeLook* look);
inline constexpr float kMotionBlurShutter = 0.5F; // (rt_motion_blur_strength's default: a 180-degree shutter)
inline constexpr float kDofStrength = 1.4F;       // (rt_dof_strength's: the f-number - engine/gfx/camera_lens.h)
inline constexpr float kFisheyeStrength = 0.75F;  // (rt_fisheye_strength's: equisolid - fisheye_lens.h kStrengthDefault)
inline constexpr float kFisheyeVignette = 0.5F;   // (rt_fisheye_vignette's)
inline constexpr float kFisheyeCircle = 0.5F;     // (rt_fisheye_circle's: rounded - the adapter's black corners, the 90s look)
struct CameraFxSettings {
    bool motion_blur = false;
    float motion_blur_strength = kMotionBlurShutter; // the shutter's share of the frame's time (0 - 1)
    bool dof = false;
    float dof_strength = kDofStrength; // the lens's f-number (0.7 - 32; engine/gfx/camera_lens.h): lower, softer away from the focus
    GradeLook grade = GradeLook::kOff;
    float grade_strength = 1.0F; // the look over the picture (0 - 1)
    float grade_vignette = 0.0F; // with a look: the corners darkened (0 - 1)
    float grade_grain = 0.0F;    // with a look: film grain (0 - 1)
    std::string grade_levels;    // rt_grade_levels: "<scene>:<look>,..." - the look of each level under rt_grade=level
    // The fisheye lens' knobs (vulkan_fisheye.h; engine/gfx/fisheye_lens.h) - the lens itself is on with the art styles
    // fisheye and fisheye_vhs ([Graphics] rt_style; style_has_lens): the camera's field of view widened and the picture
    // drawn through a 90s fisheye adapter. strength: the distortion and the widening together (0 none, 0.5 equidistant,
    // 0.75 equisolid, 1 orthographic); vignette: the adapter's dark corners; circle: 0 the whole frame, 1 a round frame
    // touching the picture's top and bottom.
    float fisheye_strength = kFisheyeStrength;
    float fisheye_vignette = kFisheyeVignette;
    float fisheye_circle = kFisheyeCircle;
    // (round FA) [debug] rt_debug_view: the lighting's debug view (vulkan_debug_view.h - "off", "lamps", ... "flicker")
    std::string debug_view = "off";
};
void set_camera_fx_settings(const CameraFxSettings& settings);
[[nodiscard]] CameraFxSettings camera_fx_settings();

} // namespace render::vulkan
