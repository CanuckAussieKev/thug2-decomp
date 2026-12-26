#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

// NOT ORIGINAL - the key of the Vulkan backend's fixed-function emulation (docs/design/vulkan.md "Fixed-function
// emulation in Vulkan"): the part of Direct3D 9's fixed-function state that changes a shader's code - the vertex format,
// lighting, fog, texture coordinate generation and transforms, point sprites, the texture stages' operations, alpha test,
// and which of the game's ps.1.1 pixel shaders replaces the stages. ff_shaders.h turns a key into GLSL;
// glsl_compiler.h compiles it to SPIR-V. Values the key doesn't hold (matrices, colours, the fog's distances, the alpha
// reference, the texture factor, the pixel shader constants) are the uniforms of ff_uniforms.h, so one shader serves
// every draw of its key.
//
// Every enumerator has Direct3D 9's own number (D3DTOP_, D3DTA_, D3DFOG_, D3DCMP_, D3DMCS_, D3DTSS_TCI_ >> 16,
// D3DFVF_), so a state block that keeps Direct3D 9's values converts field by field.
//
// The key is two halves, one per shader: VertexKey makes the vertex shader, FragmentKey the fragment shader; a pipeline
// takes both. normalised() clears what a half doesn't read (the stages after the first disabled one, the arguments an
// operation doesn't use, the lighting's fields with lighting off...), so states that draw alike share a shader. Both
// halves are plain bytes with no padding: they are compared and hashed as bytes.
namespace render::vulkan {

// D3DTEXTUREOP: a texture stage's colour or alpha operation.
enum class StageOp : uint8_t {
    kNone = 0, // (not a Direct3D value: the field unused)
    kDisable = 1,
    kSelectArg1 = 2,
    kSelectArg2 = 3,
    kModulate = 4,
    kModulate2x = 5,
    kModulate4x = 6,
    kAdd = 7,
    kAddSigned = 8,
    kAddSigned2x = 9,
    kSubtract = 10,
    kAddSmooth = 11,
    kBlendDiffuseAlpha = 12,
    kBlendTextureAlpha = 13,
    kBlendFactorAlpha = 14,
    kBlendTextureAlphaPm = 15,
    kBlendCurrentAlpha = 16,
    kPremodulate = 17,
    kModulateAlphaAddColour = 18,
    kModulateColourAddAlpha = 19,
    kModulateInvAlphaAddColour = 20,
    kModulateInvColourAddAlpha = 21,
    kBumpEnvMap = 22,
    kBumpEnvMapLuminance = 23,
    kDotProduct3 = 24,
    kMultiplyAdd = 25,
    kLerp = 26,
};

// D3DTA_: a stage argument - its source in the low three bits, and two modifiers.
enum class ArgSource : uint8_t {
    kDiffuse = 0,
    kCurrent = 1,
    kTexture = 2,
    kFactor = 3, // the texture factor (D3DRS_TEXTUREFACTOR)
    kSpecular = 4,
    kTemp = 5,
    kConstant = 6, // a stage's own constant (D3DTSS_CONSTANT): not emulated
};
constexpr uint8_t kArgSourceMask = 0x07U;
constexpr uint8_t kArgComplement = 0x10U;     // 1 - the value
constexpr uint8_t kArgAlphaReplicate = 0x20U; // the value's alpha in all four channels

[[nodiscard]] constexpr ArgSource arg_source(uint8_t arg) { return static_cast<ArgSource>(arg & kArgSourceMask); }
[[nodiscard]] constexpr uint8_t arg(ArgSource source, uint8_t modifiers = 0)
{
    return static_cast<uint8_t>(static_cast<uint8_t>(source) | modifiers);
}

// D3DTSS_TCI_ (the high half of D3DTSS_TEXCOORDINDEX, shifted down): where a stage's texture coordinates come from.
enum class TexGen : uint8_t {
    kPassThrough = 0,          // the vertex's coordinate set (the low half of TEXCOORDINDEX)
    kCameraSpaceNormal = 1,    // the normal in camera space
    kCameraSpacePosition = 2,  // the position in camera space
    kCameraSpaceReflection = 3, // the reflection vector in camera space (the game's environment maps)
    kSphereMap = 4,            // not emulated
};

// D3DFOGMODE.
enum class FogMode : uint8_t {
    kNone = 0,
    kExp = 1,
    kExp2 = 2,
    kLinear = 3,
};

// D3DCMPFUNC: the alpha test's function. kOff (not a Direct3D value): no alpha test.
enum class CompareFunc : uint8_t {
    kOff = 0,
    kNever = 1,
    kLess = 2,
    kEqual = 3,
    kLessEqual = 4,
    kGreater = 5,
    kNotEqual = 6,
    kGreaterEqual = 7,
    kAlways = 8,
};

// D3DMATERIALCOLORSOURCE: where a lit colour's material colour comes from (with D3DRS_COLORVERTEX on).
enum class ColourSource : uint8_t {
    kMaterial = 0,
    kColour1 = 1, // the vertex's diffuse colour
    kColour2 = 2, // the vertex's specular colour
};

// What replaces the texture stages: nothing (the stages run), or one of the game's ps.1.1 pixel shaders
// (render_pc/pixel_shaders.cpp), each ported to GLSL by ff_shaders.cpp.
enum class PixelProgram : uint8_t {
    kStages = 0,                    // the fixed-function texture stages
    kTextureVertexX4 = 1,           // texture x pass colour x vertex colour x4, vertex alpha x texture alpha x2
    kVertexFactor = 2,              // vertex colour x pass colour x2, vertex alpha
    kBloomCutoff = 3,               // the bloom's cut-off: the texel where it is brighter than c0, else black
    kVertexAlphaTextureAlpha = 4,   // vertex alpha x texture alpha x2, in all four channels
    kConstantAlphaTextureAlpha = 5, // c4's alpha x texture alpha x2, in all four channels
    kTextureConstantAlpha = 6,      // texture x pass colour x vertex colour x4, c4's alpha x texture alpha x2
    kMaterial = 7,                  // a material's generated shader: FragmentKey's material_* fields
};

// The vertex format's bits the key reads (D3DFVF_).
constexpr uint32_t kFvfXyz = 0x002U;
constexpr uint32_t kFvfXyzRhw = 0x004U;
constexpr uint32_t kFvfPositionMask = 0x00EU;
constexpr uint32_t kFvfNormal = 0x010U;
constexpr uint32_t kFvfDiffuse = 0x040U;
constexpr uint32_t kFvfSpecular = 0x080U;
constexpr uint32_t kFvfTexCountShift = 8;
constexpr uint32_t kFvfTexCountMask = 0xF00U;
constexpr uint32_t kFvfTexSizeShift = 16; // two bits a set from here: 0 two floats, 1 three, 2 four, 3 one
constexpr uint32_t kFvfKnownBits = 0xFFFF0FDEU;

// (NOT ORIGINAL - [Graphics] rt_pbr, gpu_vulkan/vulkan_surface.h; docs/design/vulkan.md "Per-pixel lighting and surface
// maps") FragmentKey::surface's bits. Only the material programs that end with the vertex colour - kMaterial,
// kTextureVertexX4, kTextureConstantAlpha - take them (normalised() clears them on any other key); with any bit set
// the vertex half's `surface` is 1. 0 leaves the key's bytes - and its shaders - exactly as without rt_pbr.
constexpr uint8_t kSurfaceLighting = 0x01; // the light worked out per pixel: v0's colour replaced, a specular term added
constexpr uint8_t kSurfaceMap = 0x02;      // a surface map bound at kSurfaceMapBinding (normal, roughness, height)
constexpr uint8_t kSurfaceLit = 0x04;      // lit by the draw's own lights (objects); without: the bake relit by the sun
// (round LD2) a world draw of the lit level with a light store (engine/gfx/light_store.h): lit by the light inputs, its
// own emission the store's - it keeps kSurfaceLighting's per-pixel normal and specular (vulkan_surface.h).
constexpr uint8_t kSurfaceRelit = 0x08;
// (added by cel shading - [Graphics] rt_cel, engine/gfx/rt_cel.h, vulkan_cel.h) with kSurfaceLighting: the light put in
// bands per pixel (CelUniforms at kCelUniformsBinding) - the world's vertex colour banded, or with kSurfaceLit the
// draw's lights; kSurfaceSunTraced: the sun's visibility traced per pixel (a ray query through kCelSceneBinding - the frame's TLAS); kSurfaceCelHull: the
// draw's outline - an inverted hull, its colour the ink.
// (NOT ORIGINAL - round SKIN2) kSurfaceSunTraced without kSurfaceCel, on a see-through draw lit per pixel (kSurfaceLit or
// kSurfaceRelit, with kLightInputs): a fragment that is neither the surface the light inputs were made for nor the front
// layer's traces its key light's (the sun's or the moon's) visibility itself - ff_shaders.cpp surface_sun_traced.
constexpr uint8_t kSurfaceCel = 0x10;
// (NOT ORIGINAL - round VCOLOUR; the bit round LD2 freed) with kSurfaceLighting, on an object's draw whose vertex colour
// is its material's colour (GpuStateBlock::own_colour - engine/gfx/rt_own_colour.h): the program run with the vertex's
// Cd in place of the game's neutral 0.5, so the albedo carries it - as the rays' rt::kOwnColour - and an unlit object's
// colour is no longer its light. Only where Cd is the vertex's colour (a diffuse in the vertex, unlit or lit with the
// diffuse from colour 1), never in bands (normalised clears it). With kSurfaceRelit (an object the lit level gives a light
// store) the vertex colour is kept - not the neutral (surface_light_finish): it is the material's colour, not light.
constexpr uint8_t kSurfaceOwnColour = 0x20;
constexpr uint8_t kSurfaceSunTraced = 0x40;
constexpr uint8_t kSurfaceCelHull = 0x80;
constexpr uint8_t kSurfaceKnown = kSurfaceLighting | kSurfaceMap | kSurfaceLit | kSurfaceRelit | kSurfaceCel |
                                  kSurfaceOwnColour | kSurfaceSunTraced | kSurfaceCelHull;
// VertexKey::surface's bits (1 alone: rt_pbr's inputs, as before cel shading).
constexpr uint8_t kVertexSurfaceInputs = 0x01;
constexpr uint8_t kVertexCelStream = 0x02; // the light store's flags and emission read and handed on (light_store.h)
constexpr uint8_t kVertexCelHull = 0x04;   // the position pushed out along the normal (the outline's hull)
// (NOT ORIGINAL - [Graphics] rt_water_geometry) the position moved by the water's swell, the move handed on
// (FragmentKey::water kWaterMoving - water_shader.h)
constexpr uint8_t kVertexWaterMoving = 0x08;
// (NOT ORIGINAL - round LD2, engine/gfx/light_store.h) the light store's flags read at binding 2 (kCelFlagsLocation):
// a mesh the lit level hides drawn as nothing; the vertex colour otherwise the game's (kVertexNeutralColour: not light)
constexpr uint8_t kVertexRelitColour = 0x10;
// (NOT ORIGINAL - round LD2b, docs/design/lights-data.md "LD2b") a draw shaded with the light inputs whose colour is
// never the vertex's light: its vertex colour's rgb - the original's bake on a world mesh - replaced by the game's
// neutral 0.5 (light 1 under the doubled programs), its alpha kept. Set by record_draw (vulkan_draws.cpp
// light_from_inputs) on a store draw lit per pixel, a filter (a draw multiplying what is under it) and rt_water's water
// reading the front layer.
constexpr uint8_t kVertexNeutralColour = 0x20;
// (NOT ORIGINAL - round RAMP1, render_pc/mesh_normals.h) a mesh without normals in its vertices lit per pixel: the
// normals its geometry describes, read at kNormalLocation from a stream of their own (binding kNormalStreamBinding) and
// handed to the fragment half as the surface's normal - never the fixed-function light's (that mesh has none: lit by
// ambient and emissive alone, as the original). Set by the draw's preparation only on a key that hands the surface's
// inputs on and whose vertex format has no normal.
constexpr uint8_t kVertexNormalStream = 0x40;
// The bits that hand nothing on to the fragment half (the vertex colour's own source).
constexpr uint8_t kVertexColourBits = kVertexRelitColour | kVertexNeutralColour;
// (NOT ORIGINAL - round V, per-surface lighting: gpu_vulkan/vulkan_surface_light.h; docs/design/vulkan.md "Round V")
// FragmentKey::light's bits - the byte that was the key's last spare: 0 leaves its bytes and shaders as before.
// kLightInputs: the surface's light inputs read at its pixel (kLightVisibilityBinding - kLightDepthBinding) where the
// fragment is the surface they were made for (its depth the prepass's, or a layer on it - kLayerLift): the sun's
// visibility in place of the vertex's, the occlusion on the indirect light, the lamps' light, the decals' layers - by the
// light model (surface_finish) on a draw lit per pixel;
// kLightShare: a draw whose light isn't separated (its colours lit already - an unlit prop, an animated vertex) takes
// them as shares of its colour (the direct light's share x the visibility, the rest x the occlusion) plus the lamps on
// its traced albedo - set only on a draw that doesn't add or multiply (an opaque or alpha-blended one);
// kLightDepthOnly: the prepass's draw (no colour written; only its depth and alpha test matter), with kLightDepthHalf
// for a blended one: its pixels under half opaque left out.
constexpr uint8_t kLightInputs = 0x01;
constexpr uint8_t kLightShare = 0x02;
constexpr uint8_t kLightDepthOnly = 0x04;
constexpr uint8_t kLightDepthHalf = 0x08;
// kLightGuides (with kLightInputs / kLightShare, while Ray Reconstruction denoises the view): the surface the inputs were
// made for writes its material - DLSS Ray Reconstruction's guides - into kLightGuidesBinding.
constexpr uint8_t kLightGuides = 0x10;
// (round FL - the front layer: vulkan_front_layer.h; UE5 Lumen's Front Layer Translucency) kLightFront: a see-through
// surface (glass, a blended overlay - alpha-blended, no depth written - lit per pixel, or rt_water's water) reads the
// front layer's light where it is the nearest see-through surface (its depth the front layer's): the light list's light
// there in place of its vertex's light store (kLightFrontDepthBinding - kLightFrontSunBinding). Set only in a view whose
// front layer is lit (ReSTIR GI's); the key's last bits but two stay spare.
constexpr uint8_t kLightFront = 0x20;
// (round DECAL - the deferred decal's DBuffer for the game's own overlays: vulkan_surface_light.h "layers laid")
// kLightLayer (with kLightInputs, on a see-through draw lit per pixel - blended by its alpha, writing no depth: a painted
// shadow, grime, a stain card): where the fragment lies on the surface the inputs were made for (light_find's layer test,
// kLayerLift) it was laid into that surface's material layers before the shading - its colour, roughness and F0 are the
// surface's now, lit once with it, its guides the composite - so the shaded draw discards it there; elsewhere (hanging
// off an edge, a card in the air) it is drawn as before.
// kLightLayerWrite (with kLightInputs and kLightLayer): that laying - the same draw writes its material over the
// decals' inputs (two attachments, DBuffer's blend) where it lies on the surface, nothing elsewhere; the inputs it
// writes are never read by it.
constexpr uint8_t kLightLayer = 0x40;
constexpr uint8_t kLightLayerWrite = 0x80;
constexpr uint8_t kLightKnown =
    kLightInputs | kLightShare | kLightDepthOnly | kLightDepthHalf | kLightGuides | kLightFront | kLightLayer | kLightLayerWrite;
// (round DB) How far a surface lit per pixel may lie from the prepass's surface, along its own normal, and still be lit
// as that surface (world units, inches): a layer the game lays over another - a road's painted markings, a decal
// mesh, lifted 0.5 - 1 unit (Boston's crosswalk 0.8) - and the surface under it are one surface lit once with their
// composite material (the deferred decal's model), whatever the view's angle; before, a fragment had to be within 1 %
// of the distance along the view ray, which a layer 0.8 over its surface fails at grazing views. (Ray Reconstruction's
// guides keep the exact test: the surface the prepass kept writes them.) (Round DECAL: 4 - Boston's painted shadow and
// grime cards stand 2.7 - 3.3 units off their brick walls; the same thickness in the rays - vulkan_rt_scene.h
// RAY_LAYER_LIFT: a layer on the surface a light ray leaves lets the light through.)
constexpr float kLayerLift = 4.0F;
// (NOT ORIGINAL - [Graphics] rt_water, gpu_vulkan/vulkan_water.h) FragmentKey::water: 1 - the program's colour shaded
// as water (waves, reflection, refraction, depth colour, foam, the sun's glitter) where the surface faces up - on the
// same programs as the per-pixel lighting, independent of its bits (a key may have water alone). The vertex half's
// `surface` has kVertexSurfaceInputs with it (the eye-space position handed on). Its own byte: cel shading took the
// surface byte's last bits. FragmentKey::water kWaterMoving ([Graphics] rt_water_geometry): the same, on the moving
// surface - the vertex half (VertexKey::surface kVertexWaterMoving) moves the position by the swell and hands the move on,
// and the water is shaded at the rest point.
constexpr uint8_t kWaterFlat = 1;
constexpr uint8_t kWaterMoving = 2;

// (NOT ORIGINAL - [Graphics] rt_detail; gpu_vulkan/vulkan_detail.h) FragmentKey::detail's bits - only with
// kSurfaceMap and without kSurfaceCel (normalised() clears them otherwise; the byte was a spare: 0 leaves the key's bytes
// and its shaders exactly as before):
//   kDetailMaterial - the texture's surface kind's tiling detail layer (DetailUniforms at kDetailUniformsBinding, its
//     texture at kDetailMapBinding): the albedo modulated (luminance only), its normal and roughness blended into the
//     map's, fading as its texels shrink on the screen; and the kind's real material - roughness, metalness;
//   (0x02 is free: it was rt_delight's draw-time de-lighting, retired with the offline relit data.)
//   kDetailRelief - (added by surface relief, [Graphics] rt_relief) parallax occlusion mapping: stage 0's coordinates (and
//     the surface map's, the detail's) moved to where the view ray meets the map's height field (DetailUniforms::relief),
//     the sun's light shadowed by the relief on the world's bake - the same byte's free bit, so the key stays 52 bytes.
//   (added for the characters - [Graphics] rt_characters; vulkan_surface.h "Characters") a character model's surface
//   map, lit by the draw's lights (kSurfaceLit) - the same byte's free bits, the key stays 52 bytes; never with the
//   three above (the detail block's last vector is the characters' then: DetailUniforms::character):
//   kDetailSkin - skin: the light wrapped round the terminator, red reaching furthest (a cheap subsurface scattering),
//     a faint translucency where the light comes from behind a thin edge; per texel by its colour's skin weight;
//   kDetailCloth - cloth's sheen: a soft rim of light at grazing views, tinted by the cloth (it is added to the light
//     the texture is multiplied by); with kDetailSkin too: a garment's skin-coloured texels skin, the rest cloth;
//   kDetailHair - hair: an anisotropic highlight along the strands (Kajiya-Kay, the strands along stage 0's u or v,
//     shifted along the normal by the map's height) in place of GGX's.
constexpr uint8_t kDetailMaterial = 0x01;
constexpr uint8_t kDetailRelief = 0x04;
constexpr uint8_t kDetailSkin = 0x08;
constexpr uint8_t kDetailCloth = 0x10;
constexpr uint8_t kDetailHair = 0x20;
constexpr uint8_t kDetailCharacter = kDetailSkin | kDetailCloth | kDetailHair;
constexpr uint8_t kDetailKnown = kDetailMaterial | kDetailRelief | kDetailCharacter;

// (NOT ORIGINAL - the surface trails: [Graphics] snow - gpu_vulkan/vulkan_snow.h -, [Graphics] paint_trails -
// gpu_vulkan/vulkan_paint.h; docs/design/vulkan.md "Surface trails") FragmentKey::trails: what the skaters leave on the
// level blended into the surface's colour before its light, on the same programs as the per-pixel lighting (the light is
// the vertex colour they end with, so it is lit as the surface was: the bake, the time of day, the shadows), never on
// water. kTrailSnow: the snow's cover - by how much the surface faces up (its own slope, from the screen derivatives of
// its world position) and whether it is open to the sky (the level's sky map, SnowUniforms at kSnowUniformsBinding, the
// map at kSnowSkyBinding). kTrailPaint: the paint's coat - the paint fields' texel where the surface is painted
// (PaintUniforms at kPaintUniformsBinding, the coats and their places at kPaintCoatBinding / kPaintPlaceBinding), over
// the snow's. The vertex half's `surface` has kVertexSurfaceInputs with it (the eye-space position handed on). A byte
// of the two spares: the key stays 52 bytes, and 0 leaves its bytes - and its shaders - exactly as before.
// kTrailSnowTraced (with kTrailSnow, the precipitation occlusion map traced this frame - a device with ray tracing): where
// the falling snow reaches is the map's (round W - engine/gfx/precip_occlusion.h, the rain's and the snow's one map at
// kWetMapBinding: the lines of fall slanted by the wind, traced through the level and the cut-out casters - trees,
// awnings -, not the objects), so a surface under anything drawn or in a wall's lee holds no snow; without it the sky
// map's cells (the collision seen from above).
constexpr uint8_t kTrailSnow = 1;
constexpr uint8_t kTrailPaint = 2;
constexpr uint8_t kTrailSnowTraced = 4;
// (8 spare: round LD2 deleted kTrailSnowTint - the relit tint it divided by was 1 since round MATALB)
// (NOT ORIGINAL - [Graphics] rain, gpu_vulkan/vulkan_rain.h) kTrailWet: the rain's water on the surface - its albedo
// darkened where water fills its pores or lies on it, its roughness toward still water's under a film or a puddle, rings
// on the puddles (WetUniforms at kWetUniformsBinding, the precipitation occlusion map at kWetMapBinding).
constexpr uint8_t kTrailWet = 16;
constexpr uint8_t kTrailKnown = kTrailSnow | kTrailPaint | kTrailSnowTraced | kTrailWet;
// (NOT ORIGINAL - round EQUAL, vulkan_surface_light.h "the depth laid") FragmentKey::depth: kDepthLaid - a draw of the
// per-surface shading drawn over its own depth prepass's depth (a full depth prepass and a base pass tested EQUAL with
// no depth write: UE's DDM_AllOpaque prepass with masked materials, its base pass's "masked early-Z"): the depth test
// declared before the shader (layout(early_fragment_tests)) - exact although the shader may discard or store Ray
// Reconstruction's guides, since the draw writes no depth and its fragments behind the laid depth are the ones the
// cleared-depth replay hid anyway. Its own byte: every bit of `light` is spoken for (the key grew 52 -> 56 bytes, the
// three after it spare and zero). 0 leaves the key's shaders exactly as before. Also on a kept draw that writes no
// depth (a see-through surface, a particle, a glow) shaded in such a view: its own test before the shader, exact the
// same way.
constexpr uint8_t kDepthLaid = 1;
// (NOT ORIGINAL - round RR2, engine/gfx/rt_coverage.h) kDepthUnder: the second emission of an alpha-blended draw that
// writes depth (kLightDepthHalf) - its part a half or under: drawn over the shaded surface behind it as a see-through
// surface is (blended by its alpha, no depth written, no guides, lit by its own rays); its fragments above a half - the
// pixel's surface, its first emission's - discarded.
constexpr uint8_t kDepthUnder = 2;

// The stages the key holds: the game uses up to four textures with its pixel shaders, and up to two stages without.
constexpr std::size_t kStageCount = 4;
// The directional lights the vertex shader can light with (Direct3D 9's limit for a hardware device).
constexpr std::size_t kMaxLights = 8;
// The texture coordinate sets a vertex can have.
constexpr std::size_t kMaxTexSets = 8;

// A stage's texture coordinates: which, and their transform (D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS).
struct TexCoordKey {
    uint8_t set = 0; // the vertex's coordinate set (kPassThrough)
    TexGen gen = TexGen::kPassThrough;
    uint8_t count = 0;      // D3DTTFF_COUNTn: the texture matrix is applied and n outputs kept; 0: not transformed
    bool projected = false; // D3DTTFF_PROJECTED: the coordinates are divided by their last one per pixel

    bool operator==(const TexCoordKey&) const = default;
};

// The vertex shader's half.
struct VertexKey {
    uint32_t fvf = kFvfXyz;
    bool lighting = false;          // D3DRS_LIGHTING
    bool colour_vertex = false;     // D3DRS_COLORVERTEX: the material sources below are used
    bool specular = false;          // D3DRS_SPECULARENABLE: lights' specular colour computed
    bool local_viewer = false;      // D3DRS_LOCALVIEWER: specular and reflection vectors from the real eye direction
    bool normalize_normals = false; // D3DRS_NORMALIZENORMALS
    uint8_t light_count = 0;        // the enabled lights, all directional, 0 - kMaxLights
    ColourSource diffuse_source = ColourSource::kColour1;
    ColourSource ambient_source = ColourSource::kMaterial;
    ColourSource specular_source = ColourSource::kColour2;
    ColourSource emissive_source = ColourSource::kMaterial;
    FogMode fog = FogMode::kNone; // vertex fog (D3DRS_FOGVERTEXMODE, with fog on and no table fog)
    bool range_fog = false;       // D3DRS_RANGEFOGENABLE: vertex fog by distance, not depth
    bool points = false;          // a point list: the point size is written
    bool point_scale = false;     // D3DRS_POINTSCALEENABLE: the size scaled by distance
    uint8_t coord_mask = 0;       // the stages whose texture coordinates the fragment shader reads (bit n: stage n)
    // (added by the upscaler) Motion vectors: the position this frame (the jitter taken out) and the frame before (the
    // previous position attribute, kPreviousPositionLocation, through VertexUniforms::previous_clip) handed to the
    // fragment shader. Never with pre-transformed positions.
    uint8_t motion = 0;
    uint8_t surface = 0; // (NOT ORIGINAL - rt_pbr) 1: the per-pixel lighting's inputs written (FragmentKey::surface)
    // (NOT ORIGINAL - the retro art style, vulkan_style_film.h) 1: the position snapped to a low-resolution grid and
    // the attributes interpolated affinely on the screen (VertexUniforms::retro). Never with pre-transformed positions;
    // 0 leaves the key's bytes - and its shader - exactly as without the style.
    uint8_t retro = 0;
    std::array<uint8_t, 2> spare{}; // (keeps the key free of padding: it is hashed as bytes)
    std::array<TexCoordKey, kStageCount> coords{};

    bool operator==(const VertexKey&) const = default;
};

// A texture stage's operations and arguments (D3DTSS_COLOROP... D3DTSS_ALPHAARG0).
struct StageKey {
    StageOp colour_op = StageOp::kDisable;
    uint8_t colour_arg0 = 0;
    uint8_t colour_arg1 = 0;
    uint8_t colour_arg2 = 0;
    StageOp alpha_op = StageOp::kDisable;
    uint8_t alpha_arg0 = 0;
    uint8_t alpha_arg1 = 0;
    uint8_t alpha_arg2 = 0;

    bool operator==(const StageKey&) const = default;
};

// The fragment shader's half.
struct FragmentKey {
    PixelProgram program = PixelProgram::kStages;
    uint8_t material_passes = 0;      // kMaterial: the passes, 2-4
    uint8_t material_alpha_flags = 0; // kMaterial: bit n - pass n takes its alpha from its texture alone
    CompareFunc alpha_test = CompareFunc::kOff;
    std::array<uint8_t, 4> material_modes{}; // kMaterial: each pass's blend mode (engine/gfx/mesh_formats.h)
    bool fog = false;                        // D3DRS_FOGENABLE
    FogMode table_fog = FogMode::kNone;      // D3DRS_FOGTABLEMODE: per-pixel fog (wins over vertex fog)
    bool specular_add = false;               // kStages with D3DRS_SPECULARENABLE: the specular colour added after them
    bool point_sprite = false;               // D3DRS_POINTSPRITEENABLE: every stage's coordinates are the point's
    uint8_t projected_mask = 0;              // the stages whose coordinates are projected (TexCoordKey::projected)
    uint8_t unlit = 0; // a ps.1.1 program's unlit twin (the editor's Unlit view mode): the vertex colour's rgb read as 0.5
    // (added by the upscaler) The pixel's motion written to a second colour attachment (location 1: the move from this
    // frame's place to the last frame's, in 0 - 1 of the viewport - x right, y down); the vertex half's motion with it.
    uint8_t motion = 0;
    uint8_t surface = 0; // (NOT ORIGINAL - rt_pbr) the per-pixel lighting's switches (kSurface*); 0: as the original's
    uint8_t water = 0;   // (NOT ORIGINAL - rt_water) kWaterFlat / kWaterMoving: shaded as water (above); 0: as the original's
    uint8_t detail = 0;  // (NOT ORIGINAL - rt_detail / rt_delight) the detail layer's switches (kDetail*); 0: as before
    uint8_t trails = 0;  // (NOT ORIGINAL - the surface trails) kTrail*: the snow's cover, the paint, on the colour; 0: as before
    uint8_t light = 0;   // (NOT ORIGINAL - round V, vulkan_surface_light.h) kLight*: the surface's light inputs; 0: as before
    std::array<StageKey, kStageCount> stages{};
    uint8_t depth = 0; // (NOT ORIGINAL - round EQUAL) kDepthLaid: over its prepass's depth, tested early; 0: as before
                       // (round RR2) kDepthUnder: a blended depth-writing draw's part a half or under
    std::array<uint8_t, 3> spare{}; // (keeps the shader key free of padding: it is hashed as bytes)

    bool operator==(const FragmentKey&) const = default;
};

// A draw's shaders.
struct ShaderKey {
    VertexKey vertex{};
    FragmentKey fragment{};

    bool operator==(const ShaderKey&) const = default;
};

static_assert(std::has_unique_object_representations_v<VertexKey>, "VertexKey is hashed as bytes");
static_assert(std::has_unique_object_representations_v<FragmentKey>, "FragmentKey is hashed as bytes");
constexpr std::size_t kVertexKeyBytes = 40;
constexpr std::size_t kFragmentKeyBytes = 56; // (round EQUAL: 52 + the depth byte and three spare)
static_assert(sizeof(VertexKey) == kVertexKeyBytes && sizeof(FragmentKey) == kFragmentKeyBytes, "the keys stay compact");

// The texture coordinate sets of `fvf` (0-8).
[[nodiscard]] constexpr uint32_t fvf_tex_count(uint32_t fvf) { return (fvf & kFvfTexCountMask) >> kFvfTexCountShift; }
// The floats of set `set` of `fvf` (1-4).
[[nodiscard]] uint32_t fvf_tex_size(uint32_t fvf, uint32_t set);
// Whether `fvf` is pre-transformed (screen-space positions with a reciprocal w).
[[nodiscard]] constexpr bool fvf_pre_transformed(uint32_t fvf) { return (fvf & kFvfPositionMask) == kFvfXyzRhw; }

// The textures a fragment key samples (bit n: stage n's texture, t<n>).
[[nodiscard]] uint32_t sampled_stages(const FragmentKey& key);
// Whether an operation reads arg0 / arg1 / arg2.
[[nodiscard]] bool op_reads_arg0(StageOp op);
[[nodiscard]] bool op_reads_arg1(StageOp op);
[[nodiscard]] bool op_reads_arg2(StageOp op);

// The key with what its shaders don't read cleared (and the vertex half's coordinate mask and the fragment half's
// projected mask matched to each other): equal normalised keys make the same shaders.
[[nodiscard]] ShaderKey normalised(const ShaderKey& key);
// (NOT ORIGINAL - round VCOLOUR) Whether `key` may take kSurfaceOwnColour: lit per pixel (kSurfaceLighting), not the
// relit world nor in bands, and its Cd the vertex's diffuse colour (a diffuse in the vertex; unlit, or lit with the
// diffuse from colour 1). normalised clears the bit elsewhere.
[[nodiscard]] bool takes_own_colour(const ShaderKey& key);

// (NOT ORIGINAL - round V, vulkan_surface_light.h) A kept draw's prepass: its fragment half with only its program and
// alpha test - none of the surface's keys - and kLightDepthOnly (with kLightDepthHalf for a blended draw: its pixels under
// half opaque left out). Its vertex half stays the shaded draw's, so both place every vertex alike. (Round DENOISE2) Its
// motion bit kept: the prepass writes the motion of what the light inputs are made for (vulkan_denoise.h).
[[nodiscard]] FragmentKey depth_only_fragment(FragmentKey key, bool half);

// Whether the generator emulates everything the key asks for; false names what it doesn't in `why`: bump mapping,
// premodulation, D3DTA_CONSTANT, sphere maps, more lights or stages than it has, vertex formats it doesn't read.
[[nodiscard]] bool supported(const ShaderKey& key, std::string* why);

// 64-bit FNV-1a hashes of the halves' bytes.
[[nodiscard]] uint64_t hash_of(const VertexKey& key);
[[nodiscard]] uint64_t hash_of(const FragmentKey& key);

// One line naming the key's fields, for logs and the check's report.
[[nodiscard]] std::string describe(const VertexKey& key);
[[nodiscard]] std::string describe(const FragmentKey& key);

struct VertexKeyHash {
    std::size_t operator()(const VertexKey& key) const { return static_cast<std::size_t>(hash_of(key)); }
};
struct FragmentKeyHash {
    std::size_t operator()(const FragmentKey& key) const { return static_cast<std::size_t>(hash_of(key)); }
};

} // namespace render::vulkan
