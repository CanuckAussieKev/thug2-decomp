#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gpu_vulkan/ff_key.h"

// NOT ORIGINAL - what the fixed-function emulation's shaders read besides their key (ff_key.h, ff_shaders.h): two
// uniform blocks in std140 layout and the stages' textures, all in descriptor set 0 (the view's light inputs in set 1 -
// below), and the vertex attributes'
// locations. The structs below are the blocks byte for byte (the static_asserts hold them to std140's offsets), so the
// backend fills them and copies them into a uniform buffer as they are.
//
// Matrices are Direct3D 9's as they are (D3DMATRIX, row-major, row vectors: v * M). Uploaded unchanged, GLSL reads each
// as its transpose and computes M * v - the same product - so nothing is transposed on either side.
namespace render::vulkan {

using Float4 = std::array<float, 4>;
constexpr std::size_t kMatrixFloats = 16;
using Float4x4 = std::array<float, kMatrixFloats>; // a D3DMATRIX's 16 floats, row by row

// Descriptor set 0's bindings.
constexpr uint32_t kVertexUniformsBinding = 0;
constexpr uint32_t kFragmentUniformsBinding = 1;
constexpr uint32_t kFirstTextureBinding = 2; // stage n's texture (combined image and sampler) at 2 + n
// (NOT ORIGINAL - [Graphics] rt_pbr, vulkan_surface.h) the per-pixel lighting's: read only by keys with
// FragmentKey::surface set (pushed only for their draws)
constexpr uint32_t kSurfaceUniformsBinding = 6; // SurfaceUniforms
constexpr uint32_t kSurfaceMapBinding = 7;      // stage 0's texture's surface map (kSurfaceMap)
// (added by cel shading, vulkan_cel.h) read only by keys with kSurfaceCel (pushed only for their draws); the scene
// only in the layout of a device with ray tracing (kSurfaceSunTraced)
constexpr uint32_t kCelUniformsBinding = 8; // CelUniforms (vertex and fragment)
constexpr uint32_t kCelSceneBinding = 9;    // the frame's top-level acceleration structure
// (NOT ORIGINAL - [Graphics] rt_water, vulkan_water.h) the water's: read only by keys with FragmentKey::water (pushed
// only for their draws; after cel shading's)
constexpr uint32_t kWaterUniformsBinding = 10; // WaterUniforms
constexpr uint32_t kWaterSceneBinding = 11;   // what was drawn before the view's first water: its colour
constexpr uint32_t kWaterDepthBinding = 12;   // ... its linear depth (R32F: the distance along the view, 1e9 the sky)
constexpr uint32_t kWaterSkyBinding = 13;     // the level's sky captured (rt::SkyCapture: 3 x 2 faces), or blank
constexpr uint32_t kWaterWavesBinding = 14;   // the ripples' tiling texture (slope x, slope z, height, foam pattern)
// (NOT ORIGINAL - [Graphics] rt_detail / rt_delight, vulkan_detail.h) the detail layer's: read only by keys with
// FragmentKey::detail (pushed only for their draws; after the water's)
constexpr uint32_t kDetailUniformsBinding = 15; // DetailUniforms
constexpr uint32_t kDetailMapBinding = 16;      // the surface kind's tiling detail texture (kDetailMaterial)
// (NOT ORIGINAL - [Graphics] snow, vulkan_snow.h) the snow's cover: read only by keys with FragmentKey::snow (pushed only
// for their draws; after the detail layer's)
constexpr uint32_t kSnowUniformsBinding = 17; // SnowUniforms
constexpr uint32_t kSnowSkyBinding = 18;      // the level's sky map (RG16: the top's height, its cover - engine/gfx/snow.h)
// (NOT ORIGINAL - [Graphics] paint_trails, vulkan_paint.h) the paint's coat: read only by keys with kTrailPaint (pushed
// only for their draws; after the snow's)
constexpr uint32_t kPaintUniformsBinding = 19; // PaintUniforms
constexpr uint32_t kPaintCoatBinding = 20;     // the three fields' windows side by side: the coats (RGBA8, premultiplied)
constexpr uint32_t kPaintPlaceBinding = 21;    // ... and the painted places along each field's axis (R32F)
// (NOT ORIGINAL - [Graphics] rain, vulkan_rain.h) the wet ground: read only by keys with kTrailWet (pushed only for their
// draws; after the paint's)
constexpr uint32_t kWetUniformsBinding = 22; // WetUniforms (vulkan_rain.cpp)
constexpr uint32_t kWetMapBinding = 23;      // the precipitation occlusion map (RG32UI - vulkan_precip.h)
// (NOT ORIGINAL - round SUBPIX) a relit surface's emission map (engine/gfx/rt_emission_map.h - its light store's emission is
// drawn through it, sampled as stage 0's texture is): read only by keys with kSurfaceRelit (pushed only for their draws)
constexpr uint32_t kEmissionMapBinding = 24;
// (NOT ORIGINAL - round V, per-surface lighting: vulkan_surface_light.h) the surface's light inputs, made per pixel of
// the view after its prepass: read only by keys with FragmentKey::light's kLightInputs / kLightShare / kLightFront.
// (Round FL) They are the view's, the same for every draw: descriptor set 1 (kLightInputsSet), one set a view bound once
// (vkCmdBindDescriptorSets - a per-view descriptor set, as engines bind their view-wide G-buffer and light inputs) - not
// pushed with each draw: set 0's push descriptors hold the per-draw ones (the device's push limit, 32, was reached).
constexpr uint32_t kLightInputsSet = 1;
constexpr uint32_t kLightVisibilityBinding = 0; // RGBA16F: the sun's visibility (-1: not traced), the direct share, the
                                                // indirect light's visibility (1 - the occlusion), 1 where traced
constexpr uint32_t kLightLampsBinding = 1;      // RGBA16F: the lamps' light (a white diffuser's radiance)
constexpr uint32_t kLightLampsOnBinding = 2;    // RGBA16F: ... on the surface's traced albedo (for kLightShare)
constexpr uint32_t kLightDepthBinding = 3;      // R32F: the prepass's depth (the surface the inputs were made for)
constexpr uint32_t kLightDecalsBinding = 4;     // RGBA16F: (round DB) the decals' layer over the surface's albedo - albedo x a
                                                // + rgb ((0, 0, 0, 1): none - the deferred decal's DBuffer)
constexpr uint32_t kLightGuidesBinding = 5;     // RGBA32UI storage, written: the surface's material for Ray
                                                // Reconstruction (kLightGuides; vulkan_surface_light.h)
constexpr uint32_t kLightSpecularBinding = 6;   // (path tracing, stage 5) RGBA16F: the environment's specular over the
                                                // specular albedo (ReSTIR GI's - vulkan_restir_gi.h; a 1 where made)
constexpr uint32_t kLightLayerBinding = 7;      // (round DB) RGBA16F: the decals' layer over its roughness and F0 -
                                                // roughness x a + r, F0 x a + g ((0, 0, 0, 1): none)
// (round FL - the front layer, UE5 Lumen's Front Layer Translucency: vulkan_front_layer.h) the nearest see-through
// surface in front of the prepass's and its light:
constexpr uint32_t kLightFrontDepthBinding = 8; // R32F: its depth (1: none)
constexpr uint32_t kLightFrontBinding = 9;      // RGBA16F: rgb the light list's light but the disc's and the further
                                                // bounces' (a white diffuser's radiance, pre-exposed); a its history
constexpr uint32_t kLightFrontSunBinding = 10;  // RGBA16F: rgb the disc's (the sun's or the moon's) on a white diffuser
                                                // there; a its visibility (0 - 1)
// (round U2) RGBA16F: its specular light over its specular albedo - its reflection (ReSTIR DI's lamps' and ReSTIR GI's
// sample along its material's lobe, denoised; kLightSpecularBinding's twin), pre-exposed
constexpr uint32_t kLightFrontSpecularBinding = 11;
constexpr uint32_t kLightInputCount = 12;
// (NOT ORIGINAL - round BIND) The ray-tracing material table (vulkan_rt_materials.h - its records, samplers and textures)
// as descriptor set 2: bound for the draws whose fragments trace their own light (kSurfaceSunTraced), so their rays read
// the materials every other light ray reads - the cut-outs' alpha, the seen-through surfaces' share, a bounce's hit
// surface. In the layout of a device with ray tracing only.
constexpr uint32_t kSceneMaterialsSet = 2;

// The vertex attributes' locations (a vertex format's parts in Direct3D 9's order). D3DCOLOR is
// VK_FORMAT_B8G8R8A8_UNORM: its bytes are blue, green, red, alpha, and the shader reads it as rgba.
constexpr uint32_t kPositionLocation = 0; // XYZ: three floats; XYZRHW: four
constexpr uint32_t kNormalLocation = 1;   // three floats
constexpr uint32_t kDiffuseLocation = 2;  // D3DCOLOR
constexpr uint32_t kSpecularLocation = 3; // D3DCOLOR
constexpr uint32_t kFirstTexSetLocation = 4; // set n at 4 + n: one to four floats (the vertex format's size bits)
// (added by the upscaler) The position the frame before (three floats; binding 1: the vertices the CPU wrote then, or
// the same ones) - read with VertexKey::motion.
constexpr uint32_t kPreviousPositionLocation = kFirstTexSetLocation + kMaxTexSets;
// (round LD2 - the light store, engine/gfx/light_store.h; binding 2) its flags (kStoreFlagsWord: the lamp-texel code,
// has a store / hidden - D3DCOLOR) - read with VertexKey::surface's kVertexCelStream or kVertexRelitColour - and the
// vertex's own emission (kStoreEmitWord: RGB9E5, uint) - with kVertexCelStream.
constexpr uint32_t kCelFlagsLocation = kPreviousPositionLocation + 1;
constexpr uint32_t kCelEmitLocation = kCelFlagsLocation + 1;
// (round WORLDPAINT3) its paint (kStorePaintWord: engine/gfx/rt_world_paint.h paint_word - D3DCOLOR) - with kVertexCelStream
constexpr uint32_t kWorldPaintLocation = kCelEmitLocation + 1;
constexpr uint32_t kCelStreamBinding = 2;
// (round RAMP1) the shading normals of a mesh without normals (three floats a vertex, at kNormalLocation - free on such
// a mesh) - read with VertexKey::surface's kVertexNormalStream
constexpr uint32_t kNormalStreamBinding = 3;

// Binding 0, the vertex shader's.
struct VertexUniforms {
    Float4x4 world_view{};    // world x view (Direct3D's D3DTS_WORLD x D3DTS_VIEW): positions into camera space
    Float4x4 projection{};    // D3DTS_PROJECTION
    Float4x4 normal_matrix{}; // the inverse transpose of world_view (its 3x3 part is used): normals into camera space
    std::array<Float4x4, kStageCount> texture_matrix{}; // D3DTS_TEXTURE0-3
    // x, y: 1 / the viewport's width and height (Direct3D 9's pixel centres are half a pixel from Vulkan's); z, w: the
    // viewport's left and top (pre-transformed positions are the render target's pixels)
    Float4 pixel{};
    Float4 ambient{};          // D3DRS_AMBIENT (w: kLinearLightsFlag with GpuRenderState::kLinearLights - round O)
    Float4 material_diffuse{}; // the D3DMATERIAL9
    Float4 material_ambient{};
    Float4 material_specular{};
    Float4 material_emissive{};
    Float4 material_power{}; // x: the specular power
    Float4 fog{};            // vertex fog: start, end, density (D3DRS_FOGSTART / FOGEND / FOGDENSITY)
    Float4 point{};          // D3DRS_POINTSIZE, POINTSIZE_MIN, POINTSIZE_MAX, the viewport's height
    Float4 point_scale{};    // D3DRS_POINTSCALE_A, _B, _C
    std::array<Float4, kMaxLights> light_direction{}; // in camera space, as D3DLIGHT9's Direction (from the light)
    std::array<Float4, kMaxLights> light_diffuse{};
    std::array<Float4, kMaxLights> light_specular{};
    std::array<Float4, kMaxLights> light_ambient{};
    // (added by the upscaler; read with VertexKey::motion) The previous position into the frame before's clip space
    // (its world x view x unjittered projection, Direct3D's row vectors), and this frame's jitter in Direct3D's clip
    // space (x, y: what was added to x / w and y / w) - taken out of this frame's position for the motion.
    Float4x4 previous_clip{};
    Float4 motion_jitter{};
    // (NOT ORIGINAL - the retro art style, vulkan_style_film.h; read with VertexKey::retro) x, y: the low-resolution
    // grid's cells across and down the viewport; z: how far a position moves to the grid's nearest corner (0 - 1); w: how
    // affine the interpolation is (0: perspective-correct, 1: linear on the screen).
    Float4 retro{};
    // (NOT ORIGINAL - round L, the physical light store: read with VertexKey::surface's kVertexCelStream /
    // kVertexRelitColour, declared after retro) x: the frame's pre-exposure (rt_daylight.h frame_pre_exposure) - what the
    // store's physical light is multiplied by where it is drawn (engine/gfx/light_store.h)
    Float4 light_store{};
};

// (NOT ORIGINAL - round O) VertexUniforms::ambient's w while the lights are the light store's linear light (a colour's
// alpha is never negative; the shaders test < -0.5)
constexpr float kLinearLightsFlag = -1.0F;

constexpr std::size_t kPixelShaderConstants = 8;

// Binding 1, the fragment shader's.
struct FragmentUniforms {
    std::array<Float4, kPixelShaderConstants> constant{}; // the ps.1.1 constants c0-c7 (read clamped to -1 - 1)
    Float4 texture_factor{};          // D3DRS_TEXTUREFACTOR as 0-1 rgba
    Float4 fog_colour{};              // D3DRS_FOGCOLOR as 0-1 rgba
    Float4 fog{};                     // table fog: start, end, density
    Float4 alpha_reference{};         // x: D3DRS_ALPHAREF, 0-255
    Float4 pass_tint{};               // (NOT ORIGINAL - round ALBEDO) GpuStateBlock::pass_tint: rgb, w the passes' bits
    // (NOT ORIGINAL - round SKIN, engine/gfx/rt_coverage.h) x: the seed of a blended surface's threshold at a pixel
    // (coverage_seed: -1 - a half; the comparison's a frame's seed); (round RR2) y: 1 - the rule's other parts drawn (what
    // is behind the surface's own part, its part a half or under; 0 under the comparison switch); z: 1 - the ray behind
    // the surface's own part traced (0: rt dev coverage_behind 0); y is 2 where the small shares' light is traced by
    // Russian roulette (the experiment rt dev coverage_roulette 1, a view under a temporal resolve); w: 1 - its part a half or under takes the light of
    // its kept part beside it (ff_shaders.cpp light_find_beside; 0: rt dev coverage_beside 0)
    Float4 coverage{};
};

// (NOT ORIGINAL - rt_pbr) Binding 6, the per-pixel lighting's (fragment shader). Directions are in camera space (the
// vertex shader's eye space), toward the light, normalised. vulkan_surface.cpp fills it.
struct SurfaceUniforms {
    std::array<Float4, kMaxLights> light_toward{}; // the draw's enabled lights (kSurfaceLit); a zero vector: none
    std::array<Float4, kMaxLights> light_colour{}; // their diffuse colours (rgb)
    // (round M - ff_shaders.cpp "the per-pixel lighting", engine/gfx/rt_brdf.h)
    Float4 sun{};       // toward the relit world's sun (camera space, xyz); w: 1 when there is one (also the relief's shadow)
    Float4 sun_light{}; // rgb: the sun's light per N.L (the relit store's, linear - rt_cel.h CelWorld::sun); w: millimetres
                        // a world unit (skin's curvature)
    Float4 scatter{};   // rgb: the material's diffuse mean free path (mm; skin); w: hair - 1 its strands run along u, 0 v
    Float4 params{};    // x: metalness (0 / 1); y: 1 - the reflections pass traces this surface's environment; z: the
                        // roughness without a map; w: a dielectric's F0
    Float4 sheen{};     // rgb: the sheen's colour (cloth); w: its roughness
    Float4 albedo{};    // (round MATALB) x: the factor the texture's colour takes to be the material's albedo
                        // (SurfaceDraw::albedo_scale); y, z: (round SKIN) a shine mask's coat - its strength and its
                        // mask passes packed (GpuStateBlock::surface_coat, rt_surface_class.h surface_coat); w: (round U2)
                        // the coat's material (rt_surface_class.h in_place_material)
    // (NOT ORIGINAL - round SKIN2) camera space to the world (rows, w the offset - CelUniforms::eye_to_world's twin): set
    // only for a key with kSurfaceSunTraced (its fragments' own sun rays), zero otherwise
    std::array<Float4, 3> eye_to_world{};
    // (NOT ORIGINAL - round VEIL) the forward pass's local lights (vulkan_surface_light.h surface_light_forward_lights): xy
    // the block's device address, z 1 - set only for a key with kSurfaceSunTraced, zero otherwise
    std::array<uint32_t, 4> local_lights{};
};
// (round VEIL) The forward pass's local lights block (32-bit words, ff_shaders.cpp kSurfaceLampsGlsl's SurfaceLocalLights):
// the presampled pool (vulkan_light_list.h light_pool_reader_glsl's uvec4), the light grid's picks (light_grid_reader_glsl's),
// the lamps' records (address, 1, count), then the frame's count and its pre-exposure's bits; (round DEPTH) then ReSTIR
// GI's list as this frame lit the view with it (vulkan_light_list.h FrameLightList - zero where GI didn't): the sky's
// cells and alias tables (addresses), the radiance cache (address, 1 when GI lit the view, 1 when the cache is on), the
// cache's camera and cell angle, the sky's 1 / integral and the list's table (address); (round BIND) then the rest of
// GI's list - the emitters' list and the instances' first triangles (addresses), the triangles' places in the list and
// the TLAS instances (addresses), the instances' count, the geometry table (address), the list's entries -, the disc
// (toward it, the cosine of its radius) and its radiance (rgb, its solid angle), and 1 when the scene's tables (the
// geometry table, the instances) are there - set with or without GI: the rays' cut-out casters read them
inline constexpr std::size_t kForwardLightsWords = 64;

// (added by cel shading) Binding 8 (vertex and fragment shaders): vulkan_cel.cpp fills it.
struct CelUniforms {
    Float4 bands{};      // x: the sun's steps (bands - 1); y: the bias; z: the edges' width (x fwidth); w: the bake's stops
    Float4 shadow{};     // rgb: the shadow band's tint; w: the rim's strength
    Float4 sun_world{};  // xyz: toward the scene's sun (world); w: 1 when there is one
    Float4 sun_light{};  // rgb: the relit model's sun light (light units: 1 the bake's 128); w: the rim's threshold
    std::array<Float4, 3> eye_to_world{}; // camera space (the vertex shader's eye) to the world: rows, w the offset
    Float4 ray{};        // x, y: unused (0 - the sun ray starts at local_light_offset); z: its length; w: the ambient's stops
    Float4 flatten{};    // x: the blurred sample's mip bias; y: how far the colour goes toward it; z: the residual's step
    Float4 outline{};    // x: the hull's width (pixels); y: the ink's lightness; z: its chroma; w: the fallback's shadow low
    Float4 limits{};     // x: the fallback's shadow high; y: 1 objects trace the world's mask too; z, w: unused
};

// (NOT ORIGINAL - rt_water) Binding 10, the water's (fragment shader): one per view, vulkan_water.cpp fills it. Matrices
// as the vertex block's (Direct3D's, read as their transpose: M * v).
struct WaterUniforms {
    Float4x4 eye_to_world{}; // the view's inverse: camera space -> the world
    Float4x4 world_to_eye{}; // the view
    Float4x4 projection{};   // the view's projection (camera space -> Direct3D's clip space, y up)
    Float4 viewport{};       // the view's rectangle in the target: x, y, width, height (pixels)
    Float4 target{};         // x, y: 1 / the target's width and height; z: 1 when the copy behind the water is there; w:
                             // (round POOL) 1 when the draw blends by its alpha - the alpha its body's coverage
    Float4 time{};           // x: the game's seconds; y, z: the wind's direction (world x, z); w: the wind over the body (m/s)
    Float4 waves{};          // x: unused; y: how far one sees into the water (units); z: foam; w: the texture's detail kept
    Float4 tint{};           // rgb: the water's colour; w: 1 - the texture's own (auto)
    Float4 sun{};            // xyz: toward the sun (world); w: 1 when there is one
    Float4 sun_colour{};     // rgb: the sun's colour; w: the glitter's peak
    Float4 sky{};            // rgb: the sky's colour where nothing else is known; w: 1 when the sky capture is bound
    Float4 camera{};         // xyz: the camera's position (world); w: the refraction's strength
    Float4 misc{};           // x: screen-space reflections on; y: (the rain's) the rings' cell (units, 0: none); z: the debug
                             // view; w: (the rain's) the body's openness to the sky
    // (added by the physical waves - engine/gfx/water_waves.h SeaWaves, the body drawn) the four Gerstner waves' slopes
    // (amplitude x k) and phase speeds (units a second); x the significant height Hs (units), y the peak's wavelength
    // (units), z x the ripple texture's slope, w the whitecaps' share (0 - 1)
    Float4 swell{};
    Float4 swell_speed{};
    Float4 sea{};
};

// (NOT ORIGINAL - rt_detail; round STILL) The detail textures' sampler's anisotropy (vulkan_draws.cpp detail_sampler_key)
// - the detail layer's fade reads its level of detail as that sampler resolves it.
inline constexpr uint32_t kDetailAnisotropy = 8;

// (NOT ORIGINAL - rt_detail / rt_delight) Binding 15, the detail layer's (fragment shader): vulkan_detail.cpp fills it.
struct DetailUniforms {
    Float4 scale{};    // x: the detail's tiles per unit of stage 0's coordinates; y: its strength (0 - 2); z, w: its
                       // level of detail (log2 of detail texels a pixel) where it starts to fade and where it is gone
    Float4 material{}; // x: the kind's roughness; y: the detail's roughness swing; z: metalness (0 - 1); w: how far the
                       // kind's roughness replaces the map's (0 - 1)
    Float4 delight{};  // x: the de-lighting's strength (0: none); y: the texture's mean luminance (< 0: unknown - its last
                       // mip read); z: the most the scale may brighten or darken (a factor); w: (round STILL) the
                       // detail sampler's level bias (the upscaler's - vulkan_upscale.h upscale_texture_lod_bias)
    // (added by surface relief - kDetailRelief; zeros without it) x: the relief's depth - the world units the map's
    // height's full range (0 - 1) spans: its material's relief (rt_material_table.h, millimetres); y, z: the map's level of
    // detail (log2 of its texels a pixel) where the relief starts to fade and where it is gone; w: the map's own k - the texels
    // its height's full range spans (relief_depth_of_map): the depth never goes past it (round LD4d)
    Float4 relief{};
    // (added for the characters; unused since round M - their materials are SurfaceUniforms' - kept for the layout)
    Float4 character{};
};

// (NOT ORIGINAL - [Graphics] snow) Binding 17, the snow's cover (fragment shader): one per view, vulkan_snow.cpp fills it.
struct SnowUniforms {
    Float4x4 eye_to_world{}; // the view's inverse: camera space -> the world
    Float4 map{};    // x, z: the sky map's first cell's corner (world); z: 1 / a cell's size; w: a cell's size
    Float4 range{};  // x: the heights' low; y: their span; z: the open slack (units); w: the cover's amount (0 - 1)
    Float4 size{};   // x, y: the map's columns and rows; z, w: the up share (normal y) where snow starts and where the
                     // light coat is whole (snow::slope_cover's kLeastUp, kCoatUp)
    Float4 albedo{}; // rgb: the snow's colour (before its light); w: how far the edge's noise moves the slope's rule
    Float4 slope{};  // x, y: the up share where the coat thickens and where it is full (kThinUp, kFullUp); z: the light
                     // coat's share (kCoatShare); w: unused
    // (round W) where the falling snow reaches: the precipitation occlusion map's (precip_occlusion.h reached_glsl -
    // kTrailSnowTraced reads it at kWetMapBinding, the rain's binding: one map)
    Float4 precip_fall{};
    Float4 precip_slant{};
    Float4 precip_near{};
    Float4 precip_far{};
};

// (NOT ORIGINAL - [Graphics] paint_trails) Binding 19, the paint's coat (fragment shader): one per view, vulkan_paint.cpp
// fills it.
struct PaintUniforms {
    Float4x4 eye_to_world{}; // the view's inverse: camera space -> the world
    Float4 window{};   // x: a texel (world units); y: a window's side (texels); z: 1 / a texel; w: the paint's amount (0 - 1)
    Float4 first_xy{}; // x, y: the x field's window's first texel (z, y); z, w: the y field's (x, z)
    Float4 first_z{};  // x, y: the z field's (x, y); z: the share of an axis a surface faces to read its field; w: the slack
};

constexpr std::size_t kMatrixBytes = 64;
constexpr std::size_t kVectorBytes = 16;
static_assert(offsetof(VertexUniforms, texture_matrix) == 3 * kMatrixBytes, "std140: matrices are 64 bytes");
static_assert(offsetof(VertexUniforms, pixel) == (3 + kStageCount) * kMatrixBytes, "std140");
constexpr std::size_t kVectorsBeforeLights = 10; // pixel ... point_scale
constexpr std::size_t kFragmentVectors = kPixelShaderConstants + 6;
static_assert(offsetof(VertexUniforms, light_direction) == offsetof(VertexUniforms, pixel) + (kVectorsBeforeLights * kVectorBytes),
              "std140: vectors are 16 bytes");
static_assert(offsetof(VertexUniforms, previous_clip) == offsetof(VertexUniforms, light_direction) + (4 * kMaxLights * kVectorBytes),
              "std140: no padding");
static_assert(sizeof(VertexUniforms) == offsetof(VertexUniforms, previous_clip) + kMatrixBytes + (3 * kVectorBytes),
              "std140: no padding");
static_assert(sizeof(FragmentUniforms) == kFragmentVectors * kVectorBytes, "std140: no padding");
constexpr std::size_t kSurfaceVectors = (2 * kMaxLights) + 10;
static_assert(sizeof(SurfaceUniforms) == kSurfaceVectors * kVectorBytes, "std140: no padding");
constexpr std::size_t kCelVectors = 11;
static_assert(sizeof(CelUniforms) == kCelVectors * kVectorBytes, "std140: no padding");
constexpr std::size_t kWaterVectors = 13;
static_assert(sizeof(WaterUniforms) == (3 * kMatrixBytes) + (kWaterVectors * kVectorBytes), "std140: no padding");
static_assert(sizeof(DetailUniforms) == 5 * kVectorBytes, "std140: no padding");
static_assert(sizeof(SnowUniforms) == kMatrixBytes + (9 * kVectorBytes), "std140: no padding");

} // namespace render::vulkan
