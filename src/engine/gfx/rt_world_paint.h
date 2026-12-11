#pragma once

// NOT ORIGINAL - (round WORLDPAINT) Level geometry painted by its vertex colours keeps its paint: the one rule that says
// which world meshes' vertex colours are paint, not the original's baked light, decided once a level from its data
// (render_pc/rt_world_paint.cpp gathers the level's world meshes - shown or hidden - and its light file's lamps) and
// carried a vertex in the light store (light_store.h kStorePaintFlags), which the raster's relit draws (ff_shaders.cpp
// v_world_paint) and every ray (vulkan_rt_scene.cpp hit_world_paint) read.
//
// One albedo definition (rounds ALBEDO / MATALB) keeps the vertex colour out of a world mesh's albedo: it is the
// original's bake - light. Round VCOLOUR / VCOLOUR2 took it in on objects only (rt_own_colour.h). The user's decision of
// 2026-12-11 extends that to the world: where a world mesh's texture has almost no colour of its own (white / grey), the
// vertex colour's hue and saturation are the surface's paint; its brightness stays baked light (dropped, as before - no
// doubled shadows); gradients stay light (a coloured lamp's pool baked into a white wall is light, not paint); where the
// rule can't tell, it stays light. Foundry's booth status board (white letters on white, its CLEAR box dim blue, its
// POURING box red, a world mesh coloured only by its vertex colours) drew white until this.
//
// The rule, per region of a world mesh - its triangles joined where they share a vertex, or a corner at the same place
// (kPaintWeld) whose colours are the same paint (kPaintSameColour; a dark corner - kPaintLeastByte - joins either way):
// each region is one colour in the original's paint or one smooth field of its light:
//   - (round WORLDPAINT2) a surface: its material's first pass shows the surface itself or lays it over what is behind
//     by alpha (rt_lights.h blend_shows_surface - the lamps' and the water's rule). An added glow, a light pool, a
//     subtracted shadow is drawn to give or take light: its vertex colours say how much, and their hue is the light's
//     (round WORLDPAINT2's check: 233 of the 631 painted surfaces measured were such layers - Atlanta's / Barcelona's
//     glow cards, light pools);
//   - texture: its material's first texture carries almost no colour - its texels' mean chromaticity distance from white
//     (luminance-weighted) at most kPaintTextureMostChroma (untextured: none);
//   - even: every vertex of the region (those bright enough to have a hue: kPaintLeastByte) within kPaintSameColour of
//     the region's mean chromaticity - one colour, no falloff across it;
//   - coloured: the mean at least kPaintLeastSaturation from white (a paler tint changes nothing worth the risk);
//   - rare around it: of the other materials' vertices around it (within kPaintSurroundings of its bounds, not touching
//     it - kPaintTouch: a sign's letters on its box are the same paint), fewer than kPaintRareShare have its colour (within
//     kPaintSameColour). The bake's light is a smooth field over every surface there: the sun's warm and the sky's cool
//     tints, a hall's grey, are on most of the vertices around; a paint is on its own surface alone;
//   - no lamp's light: no lamp of the level's light file within kPaintLampReach whose hue (kPaintLampLeastSaturation from
//     white at least) is the region's within kPaintLampHue degrees - its pool on a wall is light - unless the region is
//     that lamp's own fixture (a lamp point within kPaintTouch of it: a sign's other state, off, is its paint).
//   - (round WORLDPAINT2) not in water: a region on a water surface (the level's water materials - water_surfaces.h), or
//     with at least half its corners in the water - a water triangle facing up (kPaintWaterFacingUp, as the water bodies
//     count one - water_bodies.cpp) straight above the corner, its height there over the corner's by more than
//     kPaintWaterGap and at most kPaintWaterDepth - is light: the original baked the water's colour into what lies under
//     it (Training's pool tiles, 25,54,55 under its 0.15,0.52,0.56 water, 123 units down), and the water shading makes
//     that colour physically now. The depth: a pool's, a canal's or a harbour's floor seen through its water is a few
//     metres down; a moving material far above (New Orleans' sky dome, 8 400 units up - the water materials' rule takes
//     it in, the water shader's per-pixel test leaves it) is no water over the street.
// Chromaticity: the vertex colour (display-referred, 0 - 255) scaled to its largest channel, decoded (rt_display.h
// linear_from_display), as linear rg chromaticity r / (r + g + b), g / (r + g + b); white (1/3, 1/3). Distances are
// Euclidean in that plane.
//
// The thresholds (round WORLDPAINT's survey of the test levels; since round WORLDPAINT2 the game itself lists every
// region it looks at - `[debug] world_paint_regions=1`, render_pc/rt_world_paint.cpp - the one implementation's numbers,
// which tools/game/world_paint_check.ts measures against the original's frames):
//   - kPaintSameColour 0.02: Foundry's board's paint regions spread 0.000 - 0.009 (CLEAR's box, the POURING box, the
//     CLEAR letters); its gradients - the red lamp's spill across the OPERATION letters 0.141, the booth's frame 0.295 -
//     are far past it. A byte's step on a vertex of kPaintLeastByte moves its chromaticity ~0.01.
//   - kPaintRareShare 0.01: the share of the surroundings with a region's colour is two-humped over every test level and
//     Foundry - the even, coloured regions below 1 % (BO 474, foun 481, NO 501, BA 443 of their candidates) and the bulk at
//     20 % and more (the sun / sky tints: BO's 122,120,95 and 55,58,68); the board's regions measure 0.000 - 0.009.
//   - kPaintTextureMostChroma 0.02: the board's textures 0.000 (aa95b5e5, 9c046496); a grey's channels within ~5 % of each
//     other. The level textures' chroma is a continuum from 0 (no gap): 0.02 is "almost no colour".
//   - kPaintLeastSaturation 0.03: CLEAR's box, the palest paint the rule must keep, is 0.043 - 0.048.
//   - kPaintLampReach 400 / kPaintLampHue 20: the POURING and CLEAR lamps' spill on the booth lies within ~200 units and
//     on the white-to-lamp line (a few degrees); twice that reach, the hue's margin.
//   - kPaintSurroundings 200 (about 5 m: a room's or a street front's light), kPaintTouch 8 (a sign's layers lie 1 - 6
//     apart), kPaintLeastByte 16, kPaintWeld 0.05 (light_file.h kFixtureWeld).
// API-neutral and pure.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace render::rt {

inline constexpr float kPaintTextureMostChroma = 0.02F;
inline constexpr float kPaintSameColour = 0.02F;
inline constexpr float kPaintLeastSaturation = 0.03F;
inline constexpr float kPaintRareShare = 0.01F;
inline constexpr float kPaintSurroundings = 200.0F;
inline constexpr float kPaintTouch = 8.0F;
inline constexpr float kPaintLampReach = 400.0F;
inline constexpr float kPaintLampHue = 20.0F; // degrees
inline constexpr float kPaintLampLeastSaturation = 0.02F;
inline constexpr uint8_t kPaintLeastByte = 16;
inline constexpr float kPaintWeld = 0.05F;
inline constexpr float kPaintWaterGap = 0.5F;      // (a corner this close under the water's surface is on it, not in it)
inline constexpr float kPaintWaterDepth = 400.0F;  // world units (10 m)
inline constexpr float kPaintWaterFacingUp = 0.7F; // (water_bodies.cpp kFacingUp)

using PaintChroma = std::array<float, 2>; // linear rg chromaticity

// A colour's chromaticity: `rgb` display-referred (any scale - 0 - 255 bytes or 0 - 1), linear r / sum, g / sum. False
// (white) for black.
bool paint_chroma(const std::array<float, 3>& rgb, PaintChroma* out);
// The chromaticity of a linear colour (a lamp's: light_file.h light_chromaticity).
[[nodiscard]] PaintChroma paint_chroma_of_linear(const std::array<float, 3>& linear);
[[nodiscard]] float paint_distance(const PaintChroma& a, const PaintChroma& b);
// A texture's colour of its own: its texels' (R, G, B bytes) chromaticity distance from white, mean weighted by their
// linear luminance; 0 for no texels or black ones.
[[nodiscard]] float paint_texture_chroma(std::span<const std::array<uint8_t, 3>> texels);

// A world mesh as the rule reads it.
struct PaintMesh {
    std::span<const std::array<float, 3>> positions; // world space
    std::span<const uint32_t> colours;               // D3DCOLOR (0xAARRGGBB), one a position
    std::span<const std::array<uint32_t, 3>> triangles;
    uint32_t material = 0;
    float texture_chroma = 0.0F; // paint_texture_chroma of its first texture (0: untextured)
    bool textured_known = true;  // false: its texture couldn't be read - not paint
    bool water = false;          // (round WORLDPAINT2) a water surface: never paint, and what lies under it is in water
    bool surface = true;         // (round WORLDPAINT2) its first pass shows the surface (blend_shows_surface)
};
// A lamp of the level's light file: where its surfaces are and its colour.
struct PaintLamp {
    std::vector<std::array<float, 3>> points;
    std::array<float, 3> linear{1.0F, 1.0F, 1.0F}; // (luma 1: light_chromaticity)
};

// What the rule found for one region (reported by the survey and the log).
struct PaintRegion {
    std::size_t mesh = 0;
    std::vector<uint32_t> vertices;
    PaintChroma mean{};
    std::array<float, 3> mean_bytes{}; // its vertices' mean colour (R, G, B bytes)
    float spread = 0.0F;
    float saturation = 0.0F;
    float share = 0.0F;  // its colour's share of the surroundings
    bool lamp_lit = false;
    bool in_water = false; // (round WORLDPAINT2)
    bool paint = false;
    std::array<float, 3> least{};
    std::array<float, 3> most{};
    // (round WORLDPAINT2) where to look at it: its largest triangle's centre, that triangle's face normal (its winding's:
    // b - a x c - a, unit) and the radius of the circle inside it - for tools/game/world_paint_check.ts's cameras
    std::array<float, 3> aim{};
    std::array<float, 3> aim_normal{};
    float aim_radius = 0.0F;
};

// The rule over a level: `out` one vector a mesh, one byte a vertex (1: paint); `regions` (optional) every region
// looked at past the cheap tests (texture, even, coloured) - painted or not.
void decide_world_paint(std::span<const PaintMesh> meshes, std::span<const PaintLamp> lamps,
                        std::vector<std::vector<uint8_t>>* out, std::vector<PaintRegion>* regions = nullptr);

// The paint on a surface's colour, the GLSL both the raster's relit draws and the rays read (paste after rt_display.h's
// kDisplayTransferGlsl): world_paint(texel, cd) - `texel` the composed colour (linear), `cd` the vertex colour
// (display-referred, any scale) - the vertex colour's chromaticity at the texel's luminance: texel x (its linear colour /
// its luminance), held to 1 at its brightest channel (its hue kept). paint_texel is its C++ twin.
[[nodiscard]] std::array<float, 3> paint_texel(const std::array<float, 3>& texel, const std::array<float, 3>& cd);
inline constexpr std::string_view kWorldPaintGlsl =
    "#ifndef THUG2_WORLD_PAINT\n"
    "#define THUG2_WORLD_PAINT\n"
    "vec3 world_paint(vec3 texel, vec3 cd)\n"
    "{\n"
    "    float most = max(cd.r, max(cd.g, cd.b));\n"
    "    if (!(most > 0.0)) {\n"
    "        return texel;\n"
    "    }\n"
    "    vec3 paint = linear_from_display(cd / most);\n"
    "    float luma = dot(paint, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 painted = luma > 0.0 ? texel * (paint / luma) : texel;\n"
    "    float top = max(painted.r, max(painted.g, painted.b));\n"
    "    return top > 1.0 ? painted / top : painted;\n"
    "}\n"
    "#endif\n";

} // namespace render::rt
