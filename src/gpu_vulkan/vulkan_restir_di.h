#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_scene.h"

// NOT ORIGINAL - the direct light of the local lights by ReSTIR DI (path tracing plan, stage 4; docs/design/vulkan.md
// "ReSTIR DI: the lamps' light in real time"). The first real-time stage of the path tracer: the lamps and the emitting
// surfaces (the light list's local group - engine/gfx/rt_light_list.h, vulkan_light_list.h: the same lights with the same
// power as the reference path tracer's) light every pixel of a view lit per surface (vulkan_surface_light.h), its result
// written into the view's lamps inputs - the one consumer stays round V's shading. Noisy: Ray Reconstruction denoises it.
//
// Per pixel, two compute passes with ray queries (after the inputs are begun, before the lamps pass - which then draws
// nothing: one owner):
//   1. the pixel's surface - the prepass's depth gives the point, a camera ray its triangle (hit_surface: position, the
//      triangle's and the shading normal, albedo; where the ray doesn't end at the depth's point the pixel gets no lamps,
//      as the lamps pass's did) - kept for the next frame (position, normals) beside its reservoir;
//      - initial candidates: params' count of lights from the pixel's cell of the light grid round the camera (round
//        PT4c - ReGIR: each cell's slots resampled from the list toward the most a light can give the cell, kept with
//        their unbiased contribution weights; vulkan_restir_di.cpp kGridBody), outside it from the alias table by power
//        (a point uniform on an emitting
//        triangle, the lamp's own point for an analytic lamp), resampled (RIS, Talbot et al. 2005 / Bitterli et al. 2020)
//        toward the target p^ = the luminance of the light a white diffuser would get from it unshadowed (a triangle's at
//        its mean radiance: its listed power / 2 pi area - exact emission only where shaded) - the BRDF left out: the
//        inputs carry the lamps' light, the surface's shading puts it on its own material;
//      - one ray to the chosen light (vulkan_rt_scene.h ray_light: cut-outs by their alpha, seen-through surfaces by their
//        transmittance - the one light ray); a light it doesn't reach is dropped (W = 0: visibility reuse);
//      - temporal reuse: the reservoir the pixel's point had last frame (the point taken back through last frame's camera -
//        the world stands where it stood; a surface that moved fails the tests below and starts afresh), kept when that
//        surface's normal agrees (cos >= 0.9) and its plane is within 2 % of the distance; its M capped at 20 x the
//        candidates;
//   2. spatial reuse: the pixel's reservoir and those of `spatial` neighbours within 24 pixels that pass the same tests;
//      each sample weighed by its reservoir's share of every reservoir's density for it - each neighbour's target and a
//      ray from its surface (round PT4c: the generalised balance heuristic, Lin et al. 2022; was 1 / Z, Bitterli et al.
//      2020's uniform weights - neighbours' outliers kept and spread: boiling patches), a ray from the pixel in its
//      target; the temporal step keeps 1 / Z (a ray from last frame's surface). (Round BUDGET: no rays for the weights -
//      Z by the targets alone. Round LD5: the spatial step's weights the balance heuristic over every taken surface's
//      unshadowed target, the temporal step's 1 / Z but where the visible lights' factor of a light changed since last
//      frame - there the balance heuristic too.) (Round LD5) The light grid's visible lights: what the shading's ray found
//      of each pixel's light, kept a cell for 8 frames - a light its cell's rays were blocked from and reached from none
//      has its target x 1/128, one no ray tried x the share of the cell's rays that reached their light, and 2 of the 8
//      candidates are drawn from the cell's seen lights that brought the most (MegaLights' visible-light hash -
//      vulkan_restir_di.cpp kVisibleKeep). Unbiased for a scene that stands still; where the
//      scene moves, last frame's reservoir was made against last frame's occluders (the stated bias - small, a frame's
//      worth). The result (the light x its visibility x W) goes into the lamps input (a white diffuser's radiance, the
//      frame's pre-exposed unit) and on the traced albedo into lamps_on; (round BR) the same sample through the surface's
//      specular lobe (its traced F0 and roughness), over its specular albedo E, into the specular input (the shading takes
//      E x it; ReSTIR GI adds the environment's after) - the lights' specular is this pass's as their diffuse light is,
//      sampled on the light (before it was ReSTIR GI's, an emitter met by a reflected ray: sparkle); the reservoir is kept
//      for the next frame.
// The light list (local only: the sun's or the moon's disc and the sky keep their own owners - the shadows pass's
// visibility and the light store's sky with the occlusion - see the doc): the emitting triangles found by the shared
// scan (once a world, a lighting cut or a switch of the lamps' own surfaces; read back a few frames later without a
// wait, the old list used meanwhile), the analytic lamps every frame (positions and intensities as they are now - a moving
// or switching lamp needs nothing rebuilt), the alias table rebuilt on the processor when their power changes.
namespace render::vulkan {

struct Backend;
struct Image;

// (the check's) A run on the frame's scene with its lighting given here, not the game's: the primary surface from camera
// rays (no depth), the result accumulated per pixel (the full light model on the material below - the reference's
// direct light), no inputs written.
struct RestirOverrides {
    bool on = false;
    std::vector<rt::Emitter> lamps;      // the analytic lamps (x their intensity)
    std::vector<uint8_t> lamps_surfaced; // per lamp: its own surface emits (one owner: rt_path.h analytic_lamps)
    float roughness = 0.5F;              // every surface's material: its albedo x albedo_scale, these
    float f0 = 0.04F;
    float albedo_scale = 1.0F;
    uint32_t candidates = 0;  // initial candidates a pixel (0: the default)
    uint32_t spatial = 0xFFU; // spatial neighbours (0xFF: the default; 0: none)
    bool temporal = true;
    bool grid = true; // (round PT4c) the initial candidates from the light grid's cells (false: the whole list by power)
    // (round PT4d) the denoiser's settings (vulkan_light_list.h restir_denoiser_glsl): permutation sampling of the
    // temporal reuse, the boiling filter
    bool permutation = true;
    bool boiling_filter = true;
    // (round LD5) the light grid's visible lights guide the candidates and targets (vulkan_restir_di.cpp kVisibleKeep) -
    // false: the unguided estimator, the check's comparison
    bool guide = true;
    uint32_t samples = 0; // (round PICKS) independent samples a pixel, no reuse (0: the reuse)
    uint32_t seed = 0;
};
// (kept as they are: the reservoirs carry on - the lamps may move between frames; forget_restir_history drops them)
void set_restir_overrides(const RestirOverrides& overrides);
// (round RR1) The temporal reuse's history at most, in frames of candidates, by what cleans the layer's light after it. A
// reservoir's history and the denoiser's are the same average taken twice: where our own denoiser is behind the layer
// (its 64 frames) the reservoirs keep 2 (round U1 LAYERS: a sample kept 20 frames and shared with its neighbours is an
// error our denoiser shows as drifting patches); where it isn't - Ray Reconstruction alone, or nothing - they keep
// RTXDI's 20 (its maxHistoryLength default, the configuration RTXDI and RTXPT give a denoiser of DLSS-RR's kind, with
// the permutation sampling and the boiling filter of round PT4d). Measured (Barcelona's harbour at night, the camera
// panning, 1920 x 1080 DLAA + RR, the lamps input's mean over a 384 x 288 patch of pavement from frame to frame): 2
// frames +-15 %, 20 frames +-0.7 % (ours behind 2 frames: +-0.3 %); the picture's broad change a frame there 1.24 of 255
// with 2, 0.26 with 20, 0.23 with ours in front.
inline constexpr uint32_t kRestirHistoryDenoised = 2;
inline constexpr uint32_t kRestirHistoryAlone = 20;
[[nodiscard]] constexpr uint32_t restir_di_history(bool our_denoiser_behind)
{
    return our_denoiser_behind ? kRestirHistoryDenoised : kRestirHistoryAlone;
}
void forget_restir_history();
// (round STILL) The same with the backend's lock held (restart_temporal_state_locked).
void forget_restir_history_locked();
// (round LD2b - the checks': restart_light_sequence_locked) The history dropped and the passes' frame count and the
// pool's seed started again: the next frames' random numbers those of a fresh start. The caller holds the lock.
void restart_restir_sequence_locked();
// Whether the check's frames are added to the sums (the frames between, e.g. another camera's, still reuse).
void set_restir_accumulate(bool on);

// What a check run has accumulated (the frame's work finished first; the caller holds the lock).
struct RestirAccumulation {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t frames = 0;
    std::vector<std::array<float, 3>> mean;
    std::vector<std::array<float, 3>> last; // the last frame's estimate alone
    std::vector<float> last_light;          // ... its lamps' light alone (a white diffuser's - what the game's inputs carry; luma)
    uint32_t not_finite = 0;
};
bool read_restir_accumulation(Backend& state, RestirAccumulation* out);
// The sums started again at the next pass (the reservoirs kept).
void restart_restir_accumulation();

// The counts (the log, the checks).
struct RestirStats {
    uint64_t passes = 0;
    bool lighting = false;    // the last view drawn was lit by it (a live switch to the lamps pass: false at once)
    uint32_t listed = 0;      // emitting triangles in the list now
    uint32_t candidates = 0;  // (the scan's: emitting at a corner, with an area)
    uint32_t lamps = 0;       // analytic lamps
    uint64_t lists = 0;       // lists adopted (scans read back)
    bool list_ready = false;  // a scan's list in use
    double gpu_ms = 0.0;      // the passes' time on the device, the mean of the last report (0: not measured)
    uint32_t gpu_width = 0;
    uint32_t gpu_height = 0;
};
[[nodiscard]] RestirStats restir_stats();

// Whether ReSTIR lit the lamps of the view being drawn (the lamps pass then draws none - vulkan_rt_lights.h). The caller
// holds the lock.
[[nodiscard]] bool restir_lit_view(const Backend& state);

// The listener added / removed with ray tracing (vulkan_rt_scene.cpp), and the pass's objects released (the caller holds
// the lock).
void install_restir_di();
void uninstall_restir_di();
void release_restir_di(Backend& state);
// The passes for a viewport (the listener's work). The caller holds the lock. False: not this view (another tier, no
// inputs, no scene).
bool record_restir_di_pass(Backend& state, const rt::ViewDrawn& view);

// (round OM) One primary surface a view (NVIDIA's RTXDI / ReSTIR GI samples' shared G-buffer): the pixel's surface - the
// camera ray's drawn surface (trace_drawn, hit_surface) or the depth's own - written in full precision (the material as
// the surface has it - kSharedSurfaceBytes a pixel, its row-major index in the view's rectangle: at + valid, shading
// normal + roughness, triangle normal + flags (1 an object's, 2 a metal), albedo + which surface it is, F0 + its
// material's id + 1).
// (round U1 LAYERS) + a sixth row: where the point was the frame before (xyz; w 1: moved by the view's motion)
// (round RR4) + a seventh: the traced surface's triangle - its instance and primitive (their bits) and the point's
// barycentrics on it. And the record is the view's, not ReSTIR DI's: found ONCE a frame for a view, by the first pass
// that asks for it (view_primary_surfaces - by day the sun's visibility, at order kShadows), and read by every pass that
// needs the surface under a pixel: the sun's visibility (its face and whether it is an object's), ReSTIR DI, ReSTIR GI
// (which traced its own where DI lit nothing), the reflections (the triangle). Before, the sun's pass asked the scene
// for the triangle at the depth's point and again for an object there, and the reflections sent a camera ray of their
// own: three more finds of the same surface a pixel.
inline constexpr std::size_t kSharedSurfaceBytes = 112;
inline constexpr std::size_t kSharedSurfaceRows = kSharedSurfaceBytes / 16;
struct SharedPrimary {
    uint64_t address = 0; // (a device address) 0: none this frame
    uint64_t serial = 0;
    std::array<int32_t, 4> rect{};
    std::array<float, 16> to_world{};
    std::array<float, 3> eye{};
    bool check = false; // (the check's camera rays through the pixels' centres)
};
// The view's primary surfaces - found now (the primary pass recorded: the caller is outside a render pass afterwards, its
// bound state forgotten) unless they were already found for this view in this frame. `layer`: 0 the opaque surfaces' (a
// view lit per surface), 1 the front layer's (vulkan_front_layer.h); `check`: the checks' variant - camera rays through
// the pixels' centres, no depth read. An address of 0: none (no such layer in the view, no ray tracing or scene, or the
// pass couldn't be made). The caller holds the lock.
[[nodiscard]] SharedPrimary view_primary_surfaces(Backend& state, const rt::ViewDrawn& view, uint32_t layer = 0,
                                                  bool check = false);
// (the checks) How many times the primary pass was recorded (once a view a frame, however many passes read it).
[[nodiscard]] uint64_t view_primary_passes();
// (round SUBPIX - emitters smaller than a pixel: engine/gfx/rt_emission_map.h emission_splat_share) Whether this frame's
// view made the listed emitters' splat (their directly seen share the draws leave out under Ray Reconstruction), and
// its adding into the view's transparency layer (an R16G16B16A16 image in the general layout, the view's target size: the
// splat at the view's rectangle, the layer's alpha kept) - once a view, before the transparencies are drawn over it.
// The caller holds the lock.
[[nodiscard]] bool restir_splat_pending(const Backend& state);
bool restir_splat_into_layer(Backend& state, Image* layer);

// (round NOBIAS3) Which surface a pixel's primary is - the albedo row's w: none (no depth there), the camera ray's
// traced surface, or the depth's own (depth_surface: no traced triangle at the depth's point - its albedo 0).
inline constexpr float kSharedPrimaryNone = 0.0F;
inline constexpr float kSharedPrimaryTraced = 1.0F;
inline constexpr float kSharedPrimaryDepth = 2.0F;
// (`pt frames ... inputs`) The last view's primary surfaces read back (the frame's work finished first; the caller holds
// the lock): per pixel of its rectangle, row-major, the traced albedo and the kind above (round ALBEDO: and the traced
// surface's material id + 1 - rt::Material's, the record's `rt: material` lines -, 0 where none was traced). False: none
// made.
struct RestirPrimaryReadback {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<std::array<float, 4>> albedo_kind;
    std::vector<float> material;
};
bool read_restir_primary(Backend& state, RestirPrimaryReadback* out);

} // namespace render::vulkan
