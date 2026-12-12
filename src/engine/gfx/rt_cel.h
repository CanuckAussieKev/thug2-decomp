#pragma once

// NOT ORIGINAL - cel shading ([Graphics] rt_cel; docs/design/vulkan.md "Cel shading"): a rendering mode, not a filter.
// The light is put in bands where it is worked out - per pixel, in the draws' own shaders - and the rest follows:
//
//   - the world: the baked vertex colour's luminance in steps of a stop (2 / (bands - 1) stops), its hue kept, the
//     darkest steps tinted by the shadow colour (round LD2: the relit decomposition it banded with a relit level is gone
//     with the relit world - cel shading is a look over the original's light);
//   - the skater, the peds and the objects (lit by lights with normals): each light's N.L in bands per pixel (the key
//     light also by the ray-traced visibility), the shadow colour on their ambient where the key light is off, and a
//     rim light band (1 - N.V past a threshold);
//   - outlines: an inverted hull drawn behind each lit object (thicker), lines from the depth over the world (thinner),
//     the ink the surface's own colour darkened;
//   - textures flattened (rt_cel_flatten): their colour mixed toward a blurrier mip level (alpha untouched);
//   - the sky (rt_sky): the atmosphere in flat bands of elevation and the clouds' cover and shading in bands.
// The ambient occlusion and the one-bounce light passes are left out while it is on (their soft gradients are what the
// mode takes away); the ray-traced shadows' own pass too when the draws trace their own.
//
// API-neutral: the settings, what render_pc publishes, the stream's layout and the bands' formulas (the processor's
// twins of the shaders' - the check's reference). Independent of rt_style (the toon filter) - both may be on.

#include <array>
#include <cstdint>
#include <string_view>


namespace render::rt {

inline constexpr uint32_t kCelLeastBands = 2;
inline constexpr uint32_t kCelMostBands = 4;
inline constexpr float kCelBandBias = 0.15F;       // (a band's step taken a little early: the lit side wins ties)
inline constexpr float kCelAmbientStops = 1.0F;    // the sky's and bounce's light in steps of this many stops
inline constexpr float kCelResidualStep = 0.25F;   // the lamps' light in steps of this (light units: 1 the bake's 128)
inline constexpr float kCelRimThreshold = 0.62F;   // 1 - N.V past this: the rim
inline constexpr float kCelShadowLow = 0.3F;       // the fallback's shadow tint from here (light units) ...
inline constexpr float kCelShadowHigh = 0.55F;     // ... fading out by here
inline constexpr float kCelInkLightness = 0.28F;   // the outlines' ink: the surface's colour this bright ...
inline constexpr float kCelInkChroma = 1.25F;      // ... and this saturated
inline constexpr float kCelFlattenBias = 2.5F;     // rt_cel_flatten 1: the colour mixed fully toward this many mips up
inline constexpr float kCelHullPixels = 2.5F;      // an object's outline (rt_cel_outline_width 1) at 720 lines
inline constexpr float kCelWorldLinePixels = 1.0F; // the world's lines
inline constexpr std::array<float, 3> kCelShadowColour{0.62F, 0.66F, 0.86F}; // (the default: a cool blue, not grey)
inline constexpr float kCelRim = 0.5F;
inline constexpr float kCelFlatten = 0.5F;
inline constexpr float kCelMostRim = 2.0F;
inline constexpr float kCelMostOutlineWidth = 4.0F;

struct CelSettings {
    bool on = false;
    uint32_t bands = 3; // 2 - 4: the steps of the sun's light (the shadow band among them)
    std::array<float, 3> shadow_colour = kCelShadowColour; // the shadow band's tint
    float rim = kCelRim;        // the rim light's strength (0: none)
    float outline_width = 1.0F; // the outlines' width (0: none; 1: the default thickness)
    float flatten = kCelFlatten; // how far the textures' colour goes toward a blurrier mip (0 - 1)
};
void set_cel_settings(const CelSettings& settings);
[[nodiscard]] CelSettings cel_settings();
// Whether the mode is on (no lock: asked per draw).
[[nodiscard]] bool cel_shading_on();
// A number that changes whenever the settings do (render_pc writes its streams again).
[[nodiscard]] uint64_t cel_settings_serial();
// rt_cel_shadow_colour's text: "r,g,b" (each 0 - 1, or 0 - 255 when any is above 1) or "#rrggbb". False: not one.
bool parse_cel_colour(std::string_view text, std::array<float, 3>* out);

// What render_pc publishes about the lit world (render_pc/rt_light_world.h - round LD2): `relit` - ray tracing lights
// the level (its draws carry their light stores, engine/gfx/light_store.h), and the lighting state's sun light per N.L
// and sky light in the global unit (physical: the clock's, else the level's own time's).
struct CelWorld {
    bool relit = false;
    std::array<float, 3> sun{};
    std::array<float, 3> toward{0.0F, 1.0F, 0.0F}; // the sun the stream's N.L was taken toward
    // (path tracing, stage 1) the lighting's sky light on a level surface (the global unit, physical - rt_relit.h
    // RelitLighting::sky): what a path tracer's open sky gives where it has no sky table
    std::array<float, 3> sky{};
};
void set_cel_world(const CelWorld& world);
[[nodiscard]] CelWorld cel_world();
// (round SKATERLIGHT) Whether ray tracing lights the views pixel by pixel (gpu_vulkan/vulkan_surface_light.h
// view_can_be_lit: the light inputs - the sun's visibility, ReSTIR DI's lamps, ReSTIR GI's sky and bounce - give every
// surface, the skater's, the peds' and the cars' too, its light). Not under cel shading (it bands the original's light)
// nor in a multisampled frame (the inputs are single-sampled): there the world shows the original's light, and the
// objects take the game's own lights with it - one light for both. Before, they kept the one light's sun alone (pc_lights
// apply_one_light): black wherever the sun didn't reach.
[[nodiscard]] inline bool lit_per_surface(const CelWorld& world, bool cel_on, bool multisampled)
{
    return world.relit && !cel_on && !multisampled;
}
// A number that changes whenever it is set (the draws look it up again).
[[nodiscard]] uint64_t cel_world_serial();

// --- the bands (the shaders' formulas on the processor) ---------------------------------------------------------------
// An anti-aliased edge's half width, in steps (0: a hard edge - the twins' default; the shaders' comes from the
// derivatives).
struct CelEdge {
    float width = 0.0F;
};
// Rounding to whole steps, the edge at each half step.
[[nodiscard]] float cel_round(float steps, CelEdge edge);
// The sun's light in bands: N.L x visibility (0 - 1) to 0 .. 1 in bands - 1 steps.
[[nodiscard]] float cel_sun_band(float lit, CelEdge edge, uint32_t bands);
// A light's luminance in whole steps of `stops` stops (its hue kept by the caller: the factor returned).
[[nodiscard]] float cel_log_factor(float value, CelEdge edge, float stops);
// One world pixel: the bake (light units) banded.
[[nodiscard]] std::array<float, 3> cel_bake_light(const CelSettings& settings, const std::array<float, 3>& bake, CelEdge edge);
// The bake's steps for `bands` (stops).
[[nodiscard]] float cel_bake_stops(uint32_t bands);
// The outlines' ink for a colour (0 - 1).
[[nodiscard]] std::array<float, 3> cel_ink(const std::array<float, 3>& colour);

} // namespace render::rt
