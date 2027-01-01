#pragma once

// NOT ORIGINAL - (round WORLDPAINT) Level geometry painted by its vertex colours keeps its paint: the one rule that says
// which world meshes' vertex colours are paint, not the original's baked light, decided once a level from its data
// (render_pc/rt_world_paint.cpp gathers the level's world meshes - shown or hidden - and its light file's lamps) and
// carried a vertex in the light store (light_store.h kStorePaintWord - round WORLDPAINT3: the paint itself, its hue and
// brightness, not a flag on the buffer's colour), which the raster's relit draws (ff_shaders.cpp v_world_paint) and
// every ray (vulkan_rt_scene.cpp hit_world_paint) read.
//
// One albedo definition (rounds ALBEDO / MATALB) keeps the vertex colour out of a world mesh's albedo: it is the
// original's bake - light. Round VCOLOUR / VCOLOUR2 took it in on objects only (rt_own_colour.h). The user's decision of
// 2026-12-11 extends that to the world: where a world mesh's texture has almost no colour of its own (white / grey), the
// vertex colour's hue and saturation are the surface's paint; its brightness stays baked light (dropped, as before - no
// doubled shadows - but for the paint's own darkness against its surroundings: round WORLDPAINT3, below); gradients stay light (a coloured lamp's pool baked into a white wall is light, not paint); where the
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
//   - (round RAILCOLOUR) the paint's cone: a colour is the paint's when it lies within paint_cone(saturation) of the
//     paint's chromaticity - its hue within kPaintLampHue of the paint's (the circle of that radius about the paint stays
//     inside the hue's wedge), and never nearer than kPaintSameColour, one colour's step. The original showed texel x
//     vertex colour: the paint is what the vertex colour carries that neither the texture nor the light around does.
//   - texture: its material's first texture carries almost no colour against the paint - its texels' mean chromaticity
//     distance from white (luminance-weighted) at most kPaintTextureShare of the paint's (at least
//     kPaintTextureMostChroma; untextured: none): the vertices carry most of the colour shown. Until round LAMPAREA it
//     had to be within the paint's cone (0.34 of it): a teal banner (Slam City Jam's, 0.180 over a cloth of 0.078) lost
//     its teal. Before round RAILCOLOUR the texture had to be within kPaintTextureMostChroma whatever the paint: a pipe rail's
//     cool grey metal (THPS4 College's, 0.040 - the texture every rail of that level shares, painted orange, red or green by
//     its vertex colours) lost a 0.35-saturated orange;
//   - even: one paint lit unevenly - the region's corners (those bright enough to have a hue: kPaintLeastByte), weighted
//     by their brightness, have their median distance from the region's mean within its cone. The bake multiplied the
//     paint by its light: the sun's side, the shade's, a corner lit by the sky alone; most of the region shows the paint,
//     a few corners in another light don't make it two colours. A gradient (a lamp's colour falling to the wall's grey)
//     has half its corners off that hue. Before round RAILCOLOUR every corner had to lie within kPaintSameColour of the
//     mean - one flat colour: the rail's shaded paint (corners from 245,125,29 to 55,61,73 - the underside lit by the sky)
//     was light;
//   - coloured: the mean at least kPaintLeastSaturation from white (a paler tint changes nothing worth the risk);
//   - rare around it: of the other materials' vertices around it (within kPaintSurroundings of its bounds, not touching
//     it - kPaintTouch: a sign's letters on its box are the same paint), fewer than kPaintRareShare have its colour - within
//     the region's own median radius of its mean (round RAILCOLOUR: the colours the region itself shows; at least
//     kPaintSameColour). The bake's light is a smooth field over every surface there: the sun's warm and the sky's cool
//     tints, a hall's grey, a lamp's pool over the wall and the floor, are on the vertices around; a paint is on its own
//     surface alone;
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
//   - (round WORLDPAINT3) not a shade: a see-through layer (its first pass laid over what is behind by an alpha - blend 5,
//     6) on a surface (at least kPaintShadeOn of its corners within kPaintTouch of another material's surface, inside one
//     of its triangles) that only takes light away from it - each channel of its colour (linear) over the surface's
//     vertex colour there at most kPaintShadeMost - and takes the red most and the blue least (blue >= green >= red over
//     it) is the original's baked shadow: where an object stands between the sun and the ground, the sky's light is
//     what is left, and the sky is bluer than the sun - the sky as a light, as a lamp's pool is the lamp's. Atlanta's fence
//     shade (16,26,45 over the street's 117,116,100: 0.012, 0.036, 0.18), School's under the basketball hoop (19,22,36),
//     Barcelona's strips (22,28,38 and 31,35,43). Our light makes that shadow itself (the rays): painted, it was doubled.
//     Round WORLDPAINT2's measured check on the regions this takes back: 26 doubled, 3 away, 71 unseen, 2 toward (a
//     pale blue at noise level - New Orleans' 63,67,76 - and a region beside a measured green one). A hue test against the
//     sky's colour alone can't do it: Training's blue markings (0,75,128) are 8 degrees from Atlanta's shade.
// The regions' colours are the level's own (round WORLDPAINT3): the time of day's lamps recolour the vertex buffers (the
// scene lights - engine/gfx/scene_lights.h), so the rule reads the copy the geometry keeps of its own (engine_geom.h
// kept_tints); the verdict is one a level, whatever the time or the time-of-day cycle.
// A paint's brightness (round WORLDPAINT3 - the user's "brightness stays baked light", refined): the light the bake put
// at a surface is what its surroundings received, so the paint's own darkness is its luminance relative to theirs -
// paint_brightness: the region's mean vertex luminance (linear) over the median vertex luminance of the unpainted
// vertices around it (the rare test's neighbourhood - other materials within kPaintSurroundings, not touching it),
// held to 1. The surroundings' level is the light and stays dropped. Foundry's POURING box off (12,7,7) in its hall
// (median 0.0265) is 0.028 - dark, as the original shows it; lit (99,30,30) 1 - red. Its estimate is the neighbourhood's:
// a sign in a shadow the rest of the street is out of reads darker than its paint (the shadow then counted twice).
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
//     other. The level textures' chroma is a continuum from 0 (no gap): 0.02 is "almost no colour" - since round
//     RAILCOLOUR the floor of the paint's cone, which a saturated paint widens.
//   - (round RAILCOLOUR) no new number: the cone is kPaintLampHue's angle (a hue the rule already counts as the same one)
//     and kPaintSameColour's step; the median is half the region's weight. tools/game/world_paint_audit.ts over every
//     level and port of the game (101 levels): the regions painted went from 42 837 to 83 325, none taken away (the new
//     tests hold every old paint: a flat region's median is within its spread, the cone at least kPaintSameColour). The
//     survey's region measures are a continuum about the cone (no gap; a hue margin of 15 or 25 degrees would make 11 %
//     fewer or 14 % more candidates).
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
inline constexpr float kPaintTextureShare = 0.5F; // (round LAMPAREA)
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
inline constexpr float kPaintBeneathCell = 100.0F; // (round WORLDPAINT3) the surfaces' cells for a layer's beneath
inline constexpr float kPaintShadeOn = 0.5F;       // (round WORLDPAINT3) a layer's corners on a surface, at least
inline constexpr float kPaintShadeMost = 1.0F;     // (round WORLDPAINT3) a shade's colour over the surface's, at most

using PaintChroma = std::array<float, 2>; // linear rg chromaticity

// A colour's chromaticity: `rgb` display-referred (any scale - 0 - 255 bytes or 0 - 1), linear r / sum, g / sum. False
// (white) for black.
bool paint_chroma(const std::array<float, 3>& rgb, PaintChroma* out);
// The chromaticity of a linear colour (a lamp's: light_file.h light_chromaticity).
[[nodiscard]] PaintChroma paint_chroma_of_linear(const std::array<float, 3>& linear);
[[nodiscard]] float paint_distance(const PaintChroma& a, const PaintChroma& b);
// (round RAILCOLOUR) How far from a paint of `saturation` (its chromaticity's distance from white) a colour may lie and
// still be that paint: saturation x sin(kPaintLampHue), at least kPaintSameColour.
[[nodiscard]] float paint_cone(float saturation);
// (round LAMPAREA) The most colour of its own a texture may have under a paint of `saturation` (kPaintTextureShare).
[[nodiscard]] float paint_texture_most(float saturation);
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
    bool layer = false;          // (round WORLDPAINT3) its first pass lays it over what is behind by an alpha (5, 6)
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
    float radius = 0.0F; // (round RAILCOLOUR) its bright corners' median distance from the mean, weighted by brightness
    float saturation = 0.0F;
    float share = 0.0F;  // its colour's share of the surroundings
    bool lamp_lit = false;
    bool in_water = false; // (round WORLDPAINT2)
    // (round WORLDPAINT3) a see-through layer's shade: the surface under it (its vertex colours where each of the region's
    // corners lies on it - beneath_share of them), the region's colour over it (linear, a channel each), and the verdict
    std::array<float, 3> beneath_bytes{};
    float beneath_share = 0.0F;
    std::array<float, 3> over_beneath{};
    bool shade = false;
    bool paint = false;
    // (round WORLDPAINT3) a paint's own brightness: its luminance over the surroundings' light (paint_brightness)
    float brightness = 1.0F;
    float surroundings_luma = 0.0F; // (the unpainted surroundings' median vertex luminance, linear; 0: none)
    std::array<float, 3> least{};
    std::array<float, 3> most{};
    // (round WORLDPAINT2) where to look at it: its largest triangle's centre, that triangle's face normal (its winding's:
    // b - a x c - a, unit) and the radius of the circle inside it - for tools/game/world_paint_check.ts's cameras
    std::array<float, 3> aim{};
    std::array<float, 3> aim_normal{};
    float aim_radius = 0.0F;
};

// (round WORLDPAINT3) A painted vertex's word in the light store (light_store.h kStorePaintWord - a D3DCOLOR): its
// region's colour `bytes` (display-referred, any scale) scaled to 255 at its brightest channel in red, green and blue -
// the paint's hue -, and its brightness (0 - 1, linear) in alpha, at least 1 (0 is "no paint").
[[nodiscard]] uint32_t paint_word(const std::array<float, 3>& bytes, float brightness);
// (round WORLDPAINT3) A paint's own brightness (linear, 0 - 1): the region's vertex luminance over the median luminance
// of the unpainted surroundings' vertices - the light the bake put there - held to 1; 1 with no surroundings.
[[nodiscard]] float paint_brightness(float region_luma, float surroundings_luma);

// The rule over a level: `out` one vector a mesh (empty: no paint), one word a vertex (paint_word; 0: light); `regions`
// (optional) every region looked at past the cheap tests (texture, even, coloured) - painted or not.
void decide_world_paint(std::span<const PaintMesh> meshes, std::span<const PaintLamp> lamps,
                        std::vector<std::vector<uint32_t>>* out, std::vector<PaintRegion>* regions = nullptr);

// The paint on a surface's colour, the GLSL both the raster's relit draws and the rays read (paste after rt_display.h's
// kDisplayTransferGlsl): world_paint(texel, paint) - `texel` the composed colour (linear), `paint` the store's paint word
// unpacked (rgb the paint's colour, display-referred, any scale; a its brightness - 0: no paint) - the paint's
// chromaticity at the texel's luminance: texel x (its linear colour / its luminance), held to 1 at its brightest channel
// (its hue kept), x its brightness. paint_texel is its C++ twin.
[[nodiscard]] std::array<float, 3> paint_texel(const std::array<float, 3>& texel, const std::array<float, 3>& cd,
                                               float brightness = 1.0F);
inline constexpr std::string_view kWorldPaintGlsl =
    "#ifndef THUG2_WORLD_PAINT\n"
    "#define THUG2_WORLD_PAINT\n"
    "vec3 world_paint(vec3 texel, vec4 paint)\n"
    "{\n"
    "    float most = max(paint.r, max(paint.g, paint.b));\n"
    "    if (!(most > 0.0) || !(paint.a > 0.0)) {\n"
    "        return texel;\n"
    "    }\n"
    "    vec3 hue = linear_from_display(paint.rgb / most);\n"
    "    float luma = dot(hue, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 painted = luma > 0.0 ? texel * (hue / luma) : texel;\n"
    "    float top = max(painted.r, max(painted.g, painted.b));\n"
    "    return (top > 1.0 ? painted / top : painted) * paint.a;\n"
    "}\n"
    "#endif\n";

} // namespace render::rt
