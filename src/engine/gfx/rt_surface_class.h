#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "engine/gfx/rt_scene.h"

// NOT ORIGINAL - (round PT-B) How every ray meets a surface: one classification of each drawn mesh, from its material's
// first pass as the game draws it (its blend mode, its texels' alpha, its fixed alpha) and the mesh's vertex alpha -
// never from what the object is. render_pc/rt_record.cpp gives each instance its flags from it (add_instance), so the
// acceleration structure's masks (gpu_vulkan/vulkan_rt_scene.cpp instance_of), the per-pixel passes' surfaces
// (rt_relit_world's lit_per_pixel), the relit bake's rays and the path tracer all take the same class; the light a ray
// takes through a seen-through surface is the one function every light ray calls (vulkan_rt_scene.h ray_light).
// docs/design/vulkan.md "Blended surfaces in every ray".
namespace render::rt {

enum class SurfaceClass : uint8_t {
    kOpaque,        // not blended, no alpha test: any hit ends a light ray
    kCutOut,        // its alpha test cuts holes: a hit where its drawn alpha passes the test (the blended cut-outs too)
    kBlendedOpaque, // drawn blended, but its drawn alpha is 1 everywhere - nothing behind it ever shows: opaque to every
                    // ray, lit per pixel as any opaque surface (Boston's brick facades, road markings)
    kSeenThrough,   // blended with real alpha, glass, a multiply: each ray through it takes hit_blend_transmittance's
                    // share of the light (its covered part blocks, glass reflects some, a filter tints)
    kAddsLight,     // adds to or takes from what is behind (blend modes 1 - 4, 9, 10: glows, light cards, grime): no
                    // surface for a light ray - light passes it whole; a path's ray meets it for its emission
};

// The class of a mesh drawn with `material` (render_pc's material_of: its flags kTransparent, kAlphaTested,
// kTextureAlpha; its first pass's blend mode and fixed alpha; its texels' least alpha) whose least vertex alpha is
// `least_vertex_alpha` (0 - 1, the colour word's alpha / 255; 1 for a mesh without vertex colours). The rule:
//   - not blended: kCutOut where it is alpha tested, else kOpaque;
//   - blend modes 1 - 4, 9, 10 (added): kAddsLight; 7, 8, 15 (a multiply): kSeenThrough;
//   - otherwise its least drawn alpha (the coverage hit_blend gives it, vulkan_rt_materials.h material_drawn_alpha)
//     decides - blend 5 the texel's alpha, x the vertex alpha doubled (the game's pixel shader: 2 x vertex x texel, held
//     to 1) unless the pass takes the texel's alone (kTextureAlpha); blend 6 the fixed alpha; the others 1: at least 1
//     at its least (min(1, 2 x least vertex alpha x least texel alpha) for blend 5) is kBlendedOpaque - nothing behind
//     it ever shows; else a blended cut-out (kAlphaTested) is kCutOut and the rest kSeenThrough.
// The least drawn alpha of blend 5 (1 for any other blend).
float least_drawn_alpha(const Material& material, float least_vertex_alpha);
SurfaceClass surface_class(const Material& material, float least_vertex_alpha);
// Whether the vertex alpha takes part in the material's drawn alpha (blend 5 without kTextureAlpha): a mesh drawn with
// it needs its least vertex alpha read; any other's is never asked.
bool vertex_alpha_counts(const Material& material);

// (round TRAIN) The least vertex alpha (0 - 1, the colour word's alpha / 255) of `count` vertices of `stride` bytes in
// the vertex format `fvf` (rt_vertex_attributes.h - the format the buffer is drawn with); 1 without a colour (Direct3D's
// diffuse then is white) or when the bytes don't hold them. Before, the format was read against a stride of 0: no
// attribute fitted and every mesh read 1 - a sheet fading to alpha 0 at its edges took a blended-opaque class (Barcelona's
// pool sheets: opaque to every ray, the floor under them in their shadow).
float least_vertex_alpha_in(std::span<const uint8_t> bytes, uint32_t fvf, uint32_t stride, uint32_t count);

// (round FIXTURE - rt_lights.h light_volume) The vertex colours of the same vertices: the dimmest vertex's brightest
// channel byte (round HEADS: every vertex's own - before, the first vertex's, with a test that every vertex held its
// colour), and the least and most alpha bytes. `known` false without colours or vertices (Direct3D's diffuse then is
// white: no fade).
struct VertexColours {
    bool known = false;
    uint8_t brightest = 0;
    uint8_t least_alpha = 0;
    uint8_t most_alpha = 0;
    // (round VCOLOUR2 - rt_own_colour.h ConstantColour) each colour channel's least and most byte over the vertices, in
    // the colour word's order (B, G, R)
    std::array<uint8_t, 3> least_channel{};
    std::array<uint8_t, 3> most_channel{};
};
VertexColours vertex_colours_in(std::span<const uint8_t> bytes, uint32_t fvf, uint32_t stride, uint32_t count);

// (round CUTEDGE) Whether a blended surface is a cut-out by its texture: alpha-blended, each texel solid or clear but for
// the soft edge between the two - a seat, a girder, a railing, a person in the stands -, and no vertex fading it. Its
// coverage is then a shape, not a transparency: the raster draws it as every masked material is drawn under a temporal
// upscaler (UE's Masked blend mode, Unity's alpha clipping: the pixel wholly the surface's above a half, not at all
// under; the jittered frames resolve the edge), with no light traced for the edge's other half (vulkan_surface_light.cpp,
// rt_coverage.h). Glass, a painted sheet, a shadow card, a fading mesh have texels between the two and stay blended.
inline constexpr float kSoftEdgeTexels = 0.25F; // the texels neither clear nor solid at most: an edge's, not a sheet's
// ... and its tiles of 16 x 16 texels neither clear nor solid on average at most: a pattern finer than that all over (a
// fence's slats, a net) is a half-tone from afar - no shape left to cut, its mean alpha would drop or fill it whole
inline constexpr float kPatternTiles = 0.9F;
inline constexpr float kUnfadedVertex = 0.98F;  // the least vertex alpha, doubled as the game's shader has it (0x7F / 0x80)
bool cut_by_texels(const Material& material, float least_vertex_alpha);

// The instance flags (rt_scene.h InstanceFlag: kOpaque / kAlphaTested / kTransparent / kAddsLight, with kCastsShadow)
// an instance of the class takes - its kind (kWorld, kObject) and kSkinned are the caller's. A blended cut-out (its
// material kTransparent) keeps kTransparent beside kAlphaTested (a path's ray takes its coverage: hit_blend).
uint32_t surface_instance_flags(SurfaceClass surface, const Material& material);

// (round SHINE) The reflection class an instance of `material` takes on a mesh of class `surface`: glass whose
// environment pass isn't lerped into its texture (reflection_mask kReflectEverywhere - glass by a later pass covering it,
// or by its first pass being blended) is glass only where a ray can see through the mesh (kSeenThrough); on a mesh every
// ray meets as solid (opaque, blended opaque, a cut-out's solid texels) it is a shine mask - kReflectCoat, its strength
// the share the covering passes leave. Glass painted into a texture's clear texels (kReflectWhereBaseClear /
// WhereBaseOpaque - the windows in a wall's texture), water, shiny and a light-adding surface keep their class.
uint32_t reflection_class_on(const Material& material, SurfaceClass surface);

// Whether a mesh of class `surface` shows its material's painted reflection as its own colour (rt_scene.h
// Material::painted_reflection): every solid one - the picture is all there is to see where it is drawn. A pane that light
// passes (kSeenThrough, kAddsLight: glass over a room, a sheen laid on a floor) has no colour of its own: the picture on
// it is only what it mirrors, and that is traced - with its mean as well, a bank's window was a milky sheet over its
// frame and the notice behind it. Water has none anywhere.
[[nodiscard]] bool paints_reflection(const Material& material, SurfaceClass surface);
// The material an instance takes on a mesh of class `surface`: its reflection class there (reflection_class_on), its painted
// reflections black where they aren't its colour (paints_reflection). material_varies_on: whether that differs from the
// material itself.
[[nodiscard]] Material material_on(const Material& material, SurfaceClass surface);
[[nodiscard]] bool material_varies_on(const Material& material, SurfaceClass surface);

// (round SKIN) A shine mask's coat as the raster's draw takes it (Gpu::set_surface_coat - the per-pixel material's coat
// layer, the rays' hit_coat_share's twin): its strength (the material's reflectivity, 0 - 1) and its mask passes packed,
// five bits a mask pass k (0 - 2) from bit 5k - bits 0 - 1 its kind (kMaskClear / kMaskOpaque), bit 2 its alpha the
// texel's alone (else 2 x the vertex alpha x it), bits 3 - 4 its stage (the pass's number); a pass past the fourth stage
// is left out (none in the game's materials: four passes at most). All 0 where `class_on` isn't kReflectCoat.
// (Round U2) ... and every in-place class's the same way (in_place_material): the coat's material is its class's -
// the lacquer for a shine mask, the material table's glass for glass (a window painted into a wall's texture, a pane), its
// water for water - so the draw's specular lobe is the one the rays' samples take (ReSTIR GI's reflection on both layers).
struct SurfaceCoat {
    float strength = 0.0F;
    uint32_t masks = 0;
    uint32_t material = 0; // (round U2) in_place_material(class_on) - kInPlaceNone: no coat
};
SurfaceCoat surface_coat(const Material& material, uint32_t class_on);

// (round U2) The in-place classes' materials - what a surface whose class reflects in place (a shine mask's coat, glass,
// water) lays on its own material by its coat share (vulkan_rt_scene.cpp hit_surface_at, ff_shaders.cpp
// surface_coat_layer): an index into in_place_materials (kInPlaceNone for any other class).
inline constexpr uint32_t kInPlaceNone = 0;
inline constexpr uint32_t kInPlaceLacquer = 1;
inline constexpr uint32_t kInPlaceGlass = 2;
inline constexpr uint32_t kInPlaceWater = 3;
inline constexpr uint32_t kInPlaceMaterials = 4;
[[nodiscard]] uint32_t in_place_material(uint32_t reflection_class);
// Its F0 and roughness (the material table's lacquer, glass and water); kInPlaceNone's (0, 1) never laid.
struct InPlaceMaterial {
    float f0 = 0.0F;
    float roughness = 1.0F;
    bool whole = false; // laid wholly wherever the class is (water: always physical), not by the coat's share
};
[[nodiscard]] InPlaceMaterial in_place_material_values(uint32_t in_place);
// The GLSL twin: `const vec3 <table>[kInPlaceMaterials]` (F0, roughness, whole 0 / 1), `const uint <table>_NONE`, and
// `uint <function>(uint reflection_class)`.
[[nodiscard]] std::string in_place_materials_glsl(std::string_view table, std::string_view function);
inline constexpr uint32_t kCoatMaskBits = 5;
inline constexpr uint32_t kCoatMaskTexelAlpha = 4;
inline constexpr uint32_t kCoatMaskStageShift = 3;

// (lighting round A; round HEADS) Whether a mesh is the bake's shadow drawn as geometry, which the relit level hides (it
// adds no colour, only takes the light away - College's court: the fence's shadow lines): `blended` - its first pass
// drawn over what is under it, not added -, every vertex colour (ARGB words) black (luminance under 1 of 255) and it
// lets what is under it show: any class but kBlendedOpaque. A black mesh that covers wholly is no shadow laid on a
// surface but a surface - the original's darkness drawn as a closure (Training's pit behind its quarter pipes, a black
// box over the level's open edge): kept, every ray meets it. Hidden, the rays past it met the open world beyond the
// level - its ground's light, bright at noon, lit Training's hall in the reference path tracer while ReSTIR's light rays
// stopped at the hidden box: half the reference's light at the user's quarter-pipe spot. No colours: not one.
[[nodiscard]] bool baked_shadow_mesh(bool blended, SurfaceClass surface, std::span<const uint32_t> colours);

// Its name for the logs ("opaque", "cut-out", "blended opaque", "seen through", "adds light").
const char* surface_class_name(SurfaceClass surface);

} // namespace render::rt
