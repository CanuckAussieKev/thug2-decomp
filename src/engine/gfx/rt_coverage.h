#pragma once

#include <cmath>
#include <cstdint>

#include "engine/gfx/rt_dev.h"

// NOT ORIGINAL - round SKIN: a blended surface that writes depth, as the per-surface lighting keeps it (gpu_vulkan/
// vulkan_surface_light.h, the prepass). The game draws such a surface (a character's laces and headphones, a fence's soft
// edges, a sheet fading out) alpha-blended over what it drew first - and writes its depth. Under a prepass the world is
// shaded after every depth is known: the pixels such a surface keeps hide what lies behind them from the shading, so
// blending it over what is "behind" blends it over a pixel nothing drew (round V kept its pixels at least half opaque:
// for 0.5 <= alpha < 1 the colour under it was whatever the target held there - Training's skater, the shoes' and
// headphones' edges ~10^4 too bright, 61 % of the frame's light in 200 pixels). And its pixels under half opaque were
// drawn over the shaded surface behind without light inputs of their own (an object's then took its key light unshadowed).
//
// Round SKIN made its coverage stochastic (stochastic transparency - Enderton et al. 2010; UE's dithered opacity under a
// temporal resolve): each pixel, each frame, the surface wholly there or not at all, with the probability of its alpha,
// the temporal resolve averaging the frames into the blend.
//
// (round RR2) Its coverage is decided by its share of the pixel now - no chance in it. Where Ray Reconstruction is the
// view's only denoiser the dither showed as a regular dot mesh on a moving floor (Slam City Jam's lobby: a sheet of alpha
// 0.9 over a far darker room): a dropped pixel changes every guide at once (depth, motion, normal, albedo) and every
// light input, and a reconstruction that keeps what its guides say is geometry keeps the dots. No pattern removes it
// (measured: white noise, a blue-noise mask, a scrolled one - the grain's size changes, the patches stay). The rule:
//   - where its alpha is above a half the surface is the pixel's: kept in the prepass, lit with the light inputs, its
//     depth, motion and guides the pixel's (the dominant layer owns them);
//   - there, what lies behind it shows by the rest (1 - alpha): one ray on along the eye's own ray from behind the
//     fragment to the next surface the camera would see (ff_shaders.cpp surface_behind_traced). A surface further away
//     sends its light - its emission and its direct light (the light list's sample, the key light's own ray; no bounce:
//     a named compromise there) -, blended under this one's in the fragment; a surface it lies on (within the layer
//     lift: paint on its asphalt) is one surface with it - the two materials blended, lit once by the pixel's inputs.
//     Noise in the light alone, under stable guides: what a denoiser is made for. Not traced where it covers the pixel
//     but for the 8-bit alpha's last two steps (kCoverageWhole);
//   - where its alpha is a half or under, the surface behind is the pixel's (shaded as usual) and this one is drawn over
//     it as a see-through surface is: blended by its alpha, no depth written, lit by its own rays (the forward
//     translucency's - rounds SKIN2, VEIL, DEPTH), its share in the reactive mask (FragmentKey::depth kDepthUnder: a
//     second emission of the draw - vulkan_surface_light.cpp).
// The half is the same in the raster's prepass and in the rays' camera surface (vulkan_rt_scene.cpp drawn_kept), so the
// light inputs are made for the surface the raster kept. Round SKIN's rule stays as a comparison (rt dev
// coverage_by_chance 1 - the gate's "old"): the functions below with a seed.
namespace render::rt {

// The threshold: the surface is the pixel's where its alpha is above a half.
inline constexpr float kCoverageHalf = 0.5F;
// (round RR2) The alpha from which nothing is traced behind the surface: two steps of the 8-bit alpha under one - what a
// vertex alpha of 0x7F of 0x80 x a texel of 254 make (the ports whose every vertex is 0x7F: 0.4 - 0.8 % of the pixel).
inline constexpr float kCoverageWhole = 1.0F - (2.5F / 255.0F);
// (round RR2) How far from a fragment a half or under its surface's kept part may be for the fragment to take that
// part's light inputs, in pixels (ff_shaders.cpp light_find_beside): the soft edge of a cut-out - a seat, a girder, a
// fence's thread, a lace - is a band a texel wide, and its light is the light of the surface a few pixels along. Further
// than this (a texture magnified more, a pane faint all over) the fragment traces its own. A cost's bound, not a look's.
inline constexpr float kCoverageBesideReach = 8.0F;
// (round RR2 - an experiment, off: rt dev coverage_roulette 1) Russian roulette on a small share of a pixel (Arvo &
// Kirk 1990; every path tracer ends a path by its throughput so): the light a share under this one brings - a fragment
// a half or under by its alpha, what lies behind a kept fragment by 1 - alpha - traced with the probability share / this
// and counted this / share when it is: the same light on average, its rays spent where they show. Only under a temporal
// resolve; not the ray that finds what is behind (it decides the material, which the guides carry). Measured (Slam City
// Jam, 2048 x 1152 DLAA + Ray Reconstruction): 0.56 ms of the hall's shading pass (6.04 -> 5.48 - its large sheets are a
// quarter to a half opaque and trace every frame all the same), no more grain on the lobby floor (0.202 against 0.200),
// but that floor's crop dimmer (62.70 against 63.81 of 255 moving, 53.86 against 54.21 still): by inference Ray
// Reconstruction clips the rarer, brighter samples. Not worth its light; kept for the next round's comparisons.
inline constexpr float kCoverageRouletteShare = 0.25F;
// The frames the comparison's pattern cycles over.
inline constexpr uint32_t kCoverageFrames = 64;

// The seed a frame passes to the threshold: -1 - the half (round RR2: always, but under the comparison switch); the
// comparison's (round SKIN's rule, rt dev coverage_by_chance 1, under a jittered temporal resolve): the frame's serial
// within the cycle.
[[nodiscard]] inline float coverage_seed(uint64_t frame_serial, bool temporal, bool by_chance)
{
    return temporal && by_chance ? static_cast<float>(frame_serial % kCoverageFrames) : -1.0F;
}
[[nodiscard]] inline float coverage_seed(uint64_t frame_serial, bool temporal)
{
    return coverage_seed(frame_serial, temporal, dev::count(dev::Key::kCoverageByChance, 0) != 0);
}

// The comparison's threshold at pixel (x, y) - its integer coordinates - in frame `seed` of the cycle (0 - 1): interleaved gradient
// noise over the pixels (Jimenez 2014, "Next Generation Post Processing in Call of Duty: Advanced Warfare" - each pixel's
// neighbours spread over 0 - 1), each frame moved on by the golden ratio's fraction (the R1 sequence, Roberts 2018: a
// pixel's thresholds over the frames spread evenly over 0 - 1 too).
[[nodiscard]] inline float coverage_noise(uint32_t x, uint32_t y, float seed)
{
    const float inner = (0.06711056F * static_cast<float>(x)) + (0.00583715F * static_cast<float>(y));
    const float spatial = 52.9829189F * (inner - std::floor(inner));
    const float moved = (spatial - std::floor(spatial)) + (0.618034F * seed);
    return moved - std::floor(moved);
}

// The least alpha the surface keeps at pixel (x, y) in a frame of `seed`: it is there where its alpha is above it.
[[nodiscard]] inline float coverage_least(uint32_t x, uint32_t y, float seed)
{
    return seed < 0.0F ? kCoverageHalf - 1.0e-6F : coverage_noise(x, y, seed);
}
[[nodiscard]] inline bool coverage_kept(float alpha, uint32_t x, uint32_t y, float seed)
{
    return alpha > coverage_least(x, y, seed);
}

// The same in GLSL (the raster's fragments - ff_shaders.cpp - and the rays' camera surface): `pixel` the integer
// coordinates (floor(gl_FragCoord.xy) / the compute pass's pixel).
inline constexpr const char* kCoverageGlsl = R"(
float coverage_noise(uvec2 pixel, float seed)
{
    float spatial = fract(52.9829189 * fract(0.06711056 * float(pixel.x) + 0.00583715 * float(pixel.y)));
    return fract(spatial + 0.618034 * seed);
}
float coverage_least(uvec2 pixel, float seed) { return seed < 0.0 ? 0.5 - 1.0e-6 : coverage_noise(pixel, seed); }
const float COVERAGE_WHOLE = 1.0 - 2.5 / 255.0; // (kCoverageWhole)
const float COVERAGE_ROULETTE = 0.25;           // (kCoverageRouletteShare)
)";

} // namespace render::rt
