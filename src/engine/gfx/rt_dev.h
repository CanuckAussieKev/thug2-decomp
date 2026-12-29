#pragma once

#include <cstdint>
#include <string>

// NOT ORIGINAL - (round RETHINK0) the lighting's experiment switches: named numbers a measuring session sets while the
// game runs (the console's `rt dev <key> <value>`, the automation channel's `console rt dev ...` - a bench scenario's
// first lines) and the renderer's passes read each frame. Every key's default is
// what the renderer does without it - a session that sets none draws exactly the frame it drew before: a pass given a
// default passes on its own constant, and a switch that needs other shader code compiles a pipeline of its own beside
// the pass's (the pass's own shader text is never touched). Not settings: nothing is written to the ini, no Options row,
// and a key means nothing to a player - they are how a round measures one part of the lighting without the others
// (reuse cut, a clamp off, a test pass on) on the same frozen frame.
namespace render::rt::dev {

enum class Key : uint8_t {
    // ReSTIR DI (gpu_vulkan/vulkan_restir_di.cpp)
    kDiTemporal,   // 0: no temporal reuse (each frame's candidates alone)
    kDiSpatial,    // the spatial neighbours (0: none - the pixel's own reservoir shaded)
    kDiHistory,    // the reservoirs' M kept at most, in frames of candidates
    kDiCandidates, // the initial candidates a pixel
    kDiBoiling,    // 0: no boiling filter
    kDiPermute,    // 0: no permutation sampling of the temporal reuse
    kDiGuide,      // 0: the visible lights guide neither candidates nor targets
    kDiSamples, // (round PICKS) independent light samples a pixel, no reuse (0: ReSTIR DI)
    kDiDropList, // (round KEEPLIT) 1: the emitters' list dropped when the world's instances change, as before it
    kDiRealOdds, // (round DICE) 0: the independent samples from the shared picks by their average odds, as round PICKS
    kDiGuided,  // the candidates each draws from the visible lights' table (negative: the pass's own)
    // ReSTIR GI (gpu_vulkan/vulkan_restir_gi.cpp)
    kGiTemporal,
    kGiSpatial,
    kGiHistory, // the reservoirs' M kept at most (frames)
    kGiBoiling,
    kGiPermute,
    kGiCache,     // 0: one bounce - no radiance cache
    kGiCacheSamples, // (round GLOW) the samples a cache entry's light averages at most (negative: the constant)
    kGiCacheFloor,   // ... and the samples an entry keeps but by age (negative: the constant)
    kGiCacheFrames,  // ... and the frames its history fades over (negative: the constant)
    kGiCacheEnds, // 0: no path ends at a cache cell (every first vertex takes its light sample)
    // our denoiser (gpu_vulkan/vulkan_denoise.cpp)
    kDenoiseFirefly, // 0: the firefly pass brings nothing down
    kDenoiseUnderRr, // (round RR1) 1: denoiser=auto runs it in front of Ray Reconstruction too (as before round RR1)
    // the test passes and counts
    kRayProbe,   // ReSTIR DI's ray test pass after its spatial pass (vulkan_restir_di.cpp kProbeBody): 0 off, its modes there
    kDiShadeRay, // 0: the spatial pass's light ray not traced (its light taken as seen) - the pass's cost without it
    kCounts,     // 1: the passes' counts read back and logged (the cache, the queue, layer 1's tiles)
    kRrPreset,   // DLSS Ray Reconstruction's preset (0: the SDK's default; 4 D, 5 E ...)
    kCoverageByChance, // (round RR2) 1: a blended surface that writes depth kept by chance (round SKIN's rule - the old one)
    kCoverageBehind,   // (round RR2) 0: such a surface's fragments trace nothing behind them (it covers its pixel wholly)
    kCoverageBeside,   // (round RR2) 0: its fragments a half or under never take the light of its kept part beside them
    kCoverageRoulette, // (round RR2) 1: a small share of a pixel traces its light by Russian roulette (an experiment: off)
    // (round RR5 - vulkan_surface_light.cpp draw_kept) a blended surface's parts a half or under: 2 (the rule) drawn
    // together before the next draw that writes no depth, 1 all at the view's last draw, 0 each in its place (the
    // round's comparison: the same picture but where a later surface overwrote one, at the price of the switches)
    kCoverageUnderOrder,
    kPrimaryNear, // (round NEARRAY) 0: the primary surfaces' camera rays start at the eye, not near the depth's surface
    kCoverageCutOut, // (round CUTEDGE) 0: a blended surface whose texture is a cut-out (rt_surface_class.h cut_by_texels) blended
    // (round FLICK1) one mechanism at a time, for the region-flicker attribution
    kDiGrid,          // 0: ReSTIR DI's candidates from the whole list by power, not from the light grid's cells
    kGiGrid,          // 0: the secondary vertices' / front layer's local-light candidates from the pool, not the cells' picks
    kRegroup,         // (round REGROUP) 0: the bounced light's passes as compute shaders, their threads not regrouped
    kGiCacheFreeze,   // 1: the radiance cache read as it is - no update paths, no resolve
    kExposureHold,    // 1: the meter not run - the camera's exposure and the frame's pre-exposure stay as they are
    kRrInputMean,     // N > 0: the upscaler's colour replaced by its own mean over N frames of each jitter phase, then held (a still view: the upscaler's floor)
    kDiHidden,        // a kept sample the shading's ray found hidden: 0 kept (shipped), 1 emptied with its M kept, 2 emptied and M reset (both biased: a diagnosis)
    kDiUnshadowed,    // 1: ReSTIR DI's shading takes every light point as seen (no light ray): the picture without the held sample's visibility
    kDiKeptEmission,  // 1: ReSTIR DI shades with the emission its reservoir kept (what the weight was resampled by), not the point's own now
    kDiRayParallel,   // 1: the fault put back - ReSTIR DI's light ray parallel to its sample's direction from the offset start
    kDiOwnPoints,     // 1: a candidate's point on its triangle the pixel's own, not one of the frame's shared presampled points
    // (round FLICK1) the probe: any new number of gi_probe copies ReSTIR GI's kept reservoirs (layer 0, after the spatial
    // pass) in the 48 x 48 pixels of the drawn size from (gi_probe_x, gi_probe_y) and logs them - where each sample's
    // secondary point lies, its light, its weight
    kDiProbeX,        // (round FLICK1) ReSTIR DI's reservoir probe: di_probe N copies layer 0's kept reservoirs in 8 x 8 drawn
    kDiProbeY,        // pixels from (di_probe_x, di_probe_y) for N frames (512 at most) and logs how long lights and none are held
    kDiProbe,
    kGiProbeX,
    kGiProbeY,
    kGiProbe,
    kRestart,    // any new number: the light passes' sequence starts again at the next frame (histories dropped, the
                 // passes' frame numbers from 0, the cache cleared) - the frames after it the same on every run
    kCount,
};

// The key's value now (its default until set). Any thread.
[[nodiscard]] float value(Key key);
[[nodiscard]] inline bool on(Key key) { return value(key) != 0.0F; }
// The value as a count; `otherwise` where the key holds its default (a negative number: "the pass's own").
[[nodiscard]] uint32_t count(Key key, uint32_t otherwise);
// A number that changes whenever any key does (a pass that keeps what a key shaped - a pipeline, a history - compares).
[[nodiscard]] uint64_t generation();
// Whether any key is off its default (the log's line at the first frame that reads one).
[[nodiscard]] bool any_set();

void set(Key key, float number);
void reset();

// `rt dev` (the keys, their values and defaults), `rt dev <key> <value> [<key> <value> ...]`, `rt dev reset`. Returns
// what the console prints.
std::string command(const std::string& arguments);

} // namespace render::rt::dev
