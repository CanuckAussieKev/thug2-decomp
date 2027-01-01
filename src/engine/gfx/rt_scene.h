#pragma once

// NOT ORIGINAL - ray tracing's contract (docs/design/vulkan.md "Ray tracing", tasks R1-R5): what the renderer records
// each frame (R1: render_pc fills it as it walks the scene - the D3D9 path too, it costs little) and what a backend that
// traces rays is given (R2: acceleration structures, R3: the material table, R4 / R5: the effects). API-neutral: no
// Vulkan here. Direct3D 9 has no RayTracing (ray_tracing() is null); Vulkan's (gpu_vulkan) is installed when the device
// has VK_KHR_acceleration_structure + VK_KHR_ray_query and [Graphics] ray_tracing=1.
//
// The work streams meet here: change this file only by adding (a member at a struct's end, a virtual with a default
// body), so the others' branches still build.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "engine/gfx/gpu_handles.h"

namespace render::rt {

using MeshId = uint32_t;     // stable while the mesh lives; 0: none
using MaterialId = uint32_t; // an entry of the material table (R3); 0: none (shaded as untextured white)

// A mesh's triangles where the GPU already has them (the buffers render_pc draws from - nothing copied): positions are
// three floats at `position_offset` in each vertex of `vertex_stride` bytes.
struct Geometry {
    GpuVertexBuffer* vertices = nullptr;
    uint32_t vertex_offset = 0; // bytes into the buffer of the first vertex
    uint32_t vertex_stride = 0;
    uint32_t vertex_count = 0;
    uint32_t position_offset = 0;
    GpuIndexBuffer* indices = nullptr; // null: not indexed
    uint32_t index_offset = 0;         // indices (not bytes) into the buffer of the first one
    uint32_t index_count = 0;
    bool indices_32bit = false;
    bool strip = false;   // a triangle strip (the backend makes a list of it), else a list
    bool dynamic = false; // rewritten by the CPU (skinned, deformed): mesh_changed() when it is
    // (added by R1) The buffers' sizes in bytes as far as the renderer knows them (0: not known) - at least this many:
    // a share of a larger buffer gives the end of its own part - and the indices' copy in memory where the renderer
    // keeps one (16- or 32-bit as indices_32bit, from index_offset; null: none), valid while the mesh is registered.
    uint32_t vertex_buffer_bytes = 0;
    uint32_t index_buffer_bytes = 0;
    const void* cpu_indices = nullptr;
    // (added by R5's reflections) Where a hit shader finds a vertex's other attributes, in bytes from the vertex's start:
    // its first texture coordinates (two floats) and its diffuse colour (Direct3D's A8R8G8B8 - 128 is 1 for the
    // game's passes); a format of kAttributeNone: the mesh has none.
    uint32_t uv_offset = 0;
    uint32_t uv_format = 0; // kAttributeNone or kUvFloat2
    uint32_t colour_offset = 0;
    uint32_t colour_format = 0; // kAttributeNone or kColourA8R8G8B8
    // (added for the reflections' masks) How many texture coordinate sets follow one another from uv_offset (two floats
    // each: a material's pass n reads set n) - 0 read as 1 where uv_format says there are coordinates.
    uint32_t uv_sets = 0;
    // (added for the skater's smooth shading) Its vertex normal (three floats, in the mesh's own space) - what the
    // game lights it with; a format of kAttributeNone: the mesh has none. The occlusion and bounce light's rays leave
    // an object's pixel around it, not around the depth's flat, per-triangle normal.
    uint32_t normal_offset = 0;
    uint32_t normal_format = 0; // kAttributeNone or kNormalFloat3
    // (round RAMP1) A mesh without normals in its vertices: the normals its geometry describes, a buffer of their own -
    // three floats a vertex, vertex for vertex from the mesh's first (render_pc/mesh_normals.h; engine/gfx/
    // shade_normals.h). Read where normal_format is kAttributeNone; null: none - the mesh is shaded by its triangles.
    GpuVertexBuffer* normal_stream = nullptr;
    // (round PG - with `dynamic`) its triangles are another set each time it changes (the frame's particles): every
    // change is a build (made for a fast build), never a refit - a refit keeps the tree of triangles that have gone
    bool rebuilt = false;
};
inline constexpr uint32_t kAttributeNone = 0;
inline constexpr uint32_t kUvFloat2 = 1;
inline constexpr uint32_t kColourA8R8G8B8 = 1;
inline constexpr uint32_t kNormalFloat3 = 1;

enum InstanceFlag : uint32_t {
    kOpaque = 1U << 0,      // no alpha test or blend: any hit ends a shadow ray
    kAlphaTested = 1U << 1, // the material's alpha decides a hit (R3)
    kCastsShadow = 1U << 2,
    kSkinned = 1U << 3,
    kWorld = 1U << 4,       // the level's own geometry (sectors)
    kObject = 1U << 5,      // a moving object, ped, vehicle, the skater
    kTransparent = 1U << 6, // blended: seen through, casts no shadow by default
    // (path tracing, stage 3 - a Material's flags only, never an instance's) the first pass's alpha is its texel's
    // alone (the pass's flag 0x1000); else the vertex alpha x the texel's, doubled, as the game's pixel shader takes it
    kTextureAlpha = 1U << 7,
    // (round PT-B - an instance's flags only, with kTransparent) blended so that it adds to or takes from what is behind
    // (rt_surface_class.h kAddsLight): no surface for a light ray (its own instance mask)
    kAddsLight = 1U << 8,
    // (round PG - an instance's flags only, with kObject) drawn by a pass of its own after the ray-traced lighting - the
    // particles, the level's billboards (render_pc/rt_apart.h): an occluder and a surface for the light rays and the
    // secondary rays (shadows, occlusion, bounce, reflections, the path tracer), never a camera ray's surface (its pixels are not in the depth those passes read)
    kDrawnApart = 1U << 9,
    // (round EMIT - a Material's flags only) drawn with no culling (the material's two-sided flag): both its faces are
    // seen, so an emitting one sends its light from both; without it only its front (kFrontFaceSign) is ever drawn, and
    // it emits from that face alone
    kTwoSided = 1U << 10,
    // (round FIREFLY - an instance's flags only, with kDrawnApart) its vertex colour is its surface's colour, as the draw
    // takes it (the particles: a particle system's colour - its albedo, round STILL), not the bake's light the world's
    // vertex colours hold (round MATALB): every ray's albedo there the program's with that colour
    kOwnColour = 1U << 11,
    // (round GLAZING - an instance's flags only, with kWorld and kOpaque) a light-only blocker - a light file's seal
    // (light_file.h `seals`, render_pc/rt_openings.h): every light ray's occluder and surface (black) - the sun's, the
    // sky's, the lamps', the bounce light's, the path tracer's -, never a camera ray's or a reflection's (its own instance
    // mask: vulkan_rt_scene.h kMaskLightOnly); not drawn, no collision
    kLightOnly = 1U << 12,
    // (a Material's flags only) its first pass is a painted reflection: Material::painted_reflection is its colour
    kPaintedReflection = 1U << 13,
};

// (round EMIT) The front of a triangle the game draws one-sided: (b - a) x (c - a) x kFrontFaceSign points out of it, the
// corners wound as drawn (a strip's odd triangles turned back round - the ray tracing's lists, rt_relit's meshes). The
// game draws every view through the same camera convention and culls the faces wound one way on the screen, so it is
// one sign for every level - measured over the levels' one-sided floors (render_pc/rt_record.cpp world_facing, logged
// per level: their level area faces up out of this side).
inline constexpr float kFrontFaceSign = 1.0F;

// (the one lighting path - the objects' shadows) The game's lights an object is lit by (render_pc/pc_lights.cpp, as its
// draw sends them: the device's ambient, light 0 - the key light, the direct light: the sun's or the moon's -, light 1
// - the fill -, and the level's own lamps' directional part, pc_lights.h local_light_sent), colours in the device's
// units (1: full), directions the way each light travels (Direct3D's: a surface facing -direction takes it all). A
// pixel of the object in the sun's shadow loses the key light alone - what the sun brings -, as a relit world pixel
// loses its direct light alone: the fill, the ambient and the lamps stay (docs/design/vulkan.md "Each light counted
// once").
struct ObjectLight {
    std::array<float, 3> ambient{};
    std::array<float, 3> key{};
    std::array<float, 3> key_direction{0.0F, -1.0F, 0.0F};
    std::array<float, 3> fill{};
    std::array<float, 3> fill_direction{0.0F, -1.0F, 0.0F};
    std::array<float, 3> local{};
    std::array<float, 3> local_direction{0.0F, -1.0F, 0.0F};
    // (round O - pc_lights.h OneLightSent) the light store's light, linear in the global unit: key the sun, fill and
    // local the indirect probe's two sides (local's colour may be negative), ambient its c0 - nothing held to 1; false:
    // the game's display-referred lights (the original's look)
    bool linear = false;
    bool operator==(const ObjectLight&) const = default;
};
inline constexpr uint32_t kNoObjectLight = 0xFFFFFFFFU;
inline constexpr uint32_t kNoWaterSurface = 0xFFFFFFFFU; // (round WAVES: Instance::water - none)

// One draw of a mesh this frame.
struct Instance {
    MeshId mesh = 0;
    MaterialId material = 0;
    uint32_t flags = 0;
    std::array<std::array<float, 4>, 3> object_to_world{}; // rows: x' = row0 . (x, y, z, 1)
    // (the objects' shadows) its object's lights: an index into FrameRecord::object_lights (kNoObjectLight: none - the
    // world's meshes, an object drawn with its own baked colours)
    uint32_t light = kNoObjectLight;
    // (round WAVES) its water body's waves: an index into FrameRecord::water_surfaces (kNoWaterSurface: none - not water,
    // or a body not measured: still)
    uint32_t water = kNoWaterSurface;
};

// (round WAVES) A water body's waves as the water shader draws them (engine/gfx/water_waves.h SeaWaves, the weather's
// wind's way - gpu_vulkan/water_shader.h water_waves_glsl: the one water surface), for the rays that meet it.
struct WaterSurface {
    std::array<float, 4> slopes{};   // the four Gerstner waves' slopes (amplitude x k)
    std::array<float, 4> speeds{};   // their phase speeds (units a second)
    std::array<float, 4> sea{};      // Hs, the peak's wavelength (units), x the ripple texture's slope, the whitecaps' share
    std::array<float, 2> wind{};     // the wind's direction (world x, z)
    float rain = 0.0F;               // the share of the rain falling on it (the drops' rings)
    bool operator==(const WaterSurface&) const = default;
};

struct Light {
    enum class Kind : uint8_t { kAmbient, kDirectional, kPoint };
    Kind kind = Kind::kAmbient;
    std::array<float, 3> colour{};
    std::array<float, 3> direction{}; // directional: the way the light travels (normalised)
    std::array<float, 3> position{};  // point
    float radius = 0.0F;              // point
};

// (round SL - the game's own lights, as RTX Remix converts a game's) A light the level's node array defines (a
// LevelLight node: engine/gfx/scene_lights.h create_light_from_node - its dynamic light, named after the node), on or
// off: its colour at full brightness, its reach (the game's outer radius) and how bright the game has it now (0 - 1: the
// node's Brightness / 100 at load, then whatever the level's scripts set - FakeLights, which the time of day's
// transition scripts run to turn a state's lights on and the others off). The original's simulation decides it; the
// renderer only reads it.
struct GameLight {
    uint32_t owner = 0; // the node's name (its checksum)
    std::array<float, 3> position{};
    std::array<float, 3> colour{}; // its colour bytes / 255 (display-referred, as the frame's point lights): brightness 1
    float radius = 0.0F;
    float strength = 0.0F;
};

struct Camera {
    uint32_t viewport = 0;
    std::array<std::array<float, 4>, 4> view{};       // D3D's row-vector layout, as GpuTransform's matrices
    std::array<std::array<float, 4>, 4> projection{};
    std::array<float, 3> position{};
};

inline constexpr uint32_t kNoEnvironmentPass = 0xFFFFFFFFU; // (Material::environment_pass: none)

// A surface as a hit shader reads it (R3): its first pass's texture and how it is used.
struct Material {
    GpuTexture* texture = nullptr; // null: untextured
    uint32_t uv_set = 0;
    uint32_t blend = 0; // the pass's blend mode, as the game's material passes number them
    float alpha_ref = 0.0F;
    std::array<float, 4> colour{1.0F, 1.0F, 1.0F, 1.0F};
    uint32_t flags = 0; // InstanceFlag's kAlphaTested / kTransparent where they come from the material; kTextureAlpha
    // (R3) how the texture is sampled, as the pass's sampler states: address modes as gpu_value::kAddress* (1 wrap,
    // 2 mirror, 3 clamp, 4 border - transparent black, 5 mirror once: read as mirror), the filter as gpu_value::kFilter*
    // (none / point: nearest, linear / anisotropic: linear). alpha_ref above is 0..1 (Direct3D's ALPHAREF / 255), passed
    // when the texel's alpha (times colour's) is at least it, as the alpha test's GREATEREQUAL.
    uint32_t address_u = 1;
    uint32_t address_v = 1;
    uint32_t filter = 2;
    // (added by R5's reflections) How much the surface mirrors its surroundings (0 - 1; 0: not at all): the game marks
    // a shiny surface with an environment-mapped pass, whose strength (the pass's colour and fixed alpha) is this; and
    // which pass that is (its index; kNoEnvironmentPass: none).
    float reflectivity = 0.0F;
    uint32_t environment_pass = kNoEnvironmentPass;
    // (added for the water and glass) What kind of reflective surface it is (kReflectShiny / Water / Glass; render_pc/rt_record.cpp
    // classify_reflective says how it is told): it picks the Fresnel reflectance face-on and the reflection's roughness.
    uint32_t reflection_class = 0;
    // (added for the glass) Whether the environment pass is lerped in by the pass before's alpha (blend modes 12 / 13:
    // kReflectWhereBaseClear / WhereBaseOpaque - the game's windows painted into a wall's texture, the environment map
    // drawn there in place of the texture: the glass's own colour is put back under the reflection) or not
    // (kReflectEverywhere). Where it reflects is mask_passes' (below) - that pass among them.
    uint32_t reflection_mask = 0;
    // (added for the walls with windows) The passes whose texels say where the reflection shows (MaskPass): the game's
    // later passes drawn over the environment-mapped one (a wall texture whose clear parts are its windows, the
    // environment map under it), and the pass whose alpha blend modes 12 / 13 lerp the environment in by. The weight is
    // the reflectivity times each one's factor at the pixel (unused ones: kind kMaskNone).
    struct MaskPass {
        GpuTexture* texture = nullptr; // null: untextured (alpha 1)
        uint32_t kind = 0;             // kMaskNone / kMaskClear (1 - a) / kMaskOpaque (a)
        uint32_t uv_set = 0;           // the texture coordinate set (the pass's number)
        uint32_t address_u = 1;        // as above (gpu_value::kAddress*)
        uint32_t address_v = 1;
        bool texture_alpha = false; // a = the texel's alpha (the pass's flag 0x1000), else the vertex alpha x the
                                    // texel's, doubled (clamped to 1), as the game's pixel shader takes it
        bool operator==(const MaskPass&) const = default;
    };
    static constexpr std::size_t kMaskPasses = 3;
    std::array<MaskPass, kMaskPasses> mask_passes{};
    // (round BIAS) The later passes the game composes over the first into the surface's colour (render_pc/pixel_shaders.cpp
    // generated_pixel_shader: r0 = the first pass, each later one blended into it by its mode) - the colour the frame's
    // shading lights. A hit's base colour is the same composite (vulkan_rt_materials.h material_colour), so every ray
    // reflects off the surface the frame shows: before, the first pass alone - BO's bank windows (a frosted white pass
    // under a dark one with the lit panes' holes) white in every ray and the path tracer, ~3 x the frame's albedo.
    // An environment-mapped pass is a painted reflection, `painted_reflection` its picture's mean texel (below); pass
    // k + 1 is layers[k] (mode 0: none).
    struct LayerPass {
        GpuTexture* texture = nullptr;           // null: untextured (white)
        uint32_t mode = 0;                       // its blend mode (kBlendMode*, 1 - 13); 0: not composed
        uint32_t uv_set = 0;                     // its texture coordinate set (the pass's number)
        uint32_t address_u = 1;                  // as above (gpu_value::kAddress*)
        uint32_t address_v = 1;
        bool texture_alpha = false;              // its alpha the texel's (flag 0x1000), else 2 x the vertex alpha x it
        std::array<float, 4> colour{1.0F, 1.0F, 1.0F, 0.0F}; // the pass's colour doubled (rgb) and its fixed alpha
        bool environment = false; // environment mapped: its texel `painted_reflection`, everywhere
        std::array<float, 4> painted_reflection{};
        bool operator==(const LayerPass&) const = default;
    };
    static constexpr std::size_t kLayerPasses = 3;
    std::array<LayerPass, kLayerPasses> layers{};
    // The colour a painted reflection gives its surface. The game draws its shiny things - a steel rail, a chromed
    // truss, a window in a wall's texture - with a small picture of a reflection in place of (or over) their texture, lit by
    // the same vertex light as any texture: that picture is the only place the surface's own colour is in the game's data.
    // Where on the picture a pixel reads turns with the view, so the surface itself has its mean (the texels' mean light -
    // RayTracing::texture_mean) at every pixel, x the pass's colour, blended as the pass is; the reflection over it is
    // the one light model's, of the world that is there. Lit as a picture, its highlights were a second reflection (a
    // night city's lit squares white under the lamps - round BIAS); taken as black, as from then on, every surface the
    // game draws so was its texture's clear part: black (San Jose's rails, 0.01 for 0.32). Water has none (black): what
    // is seen in water is its body and its reflection, both physical; nor has a pane light passes, whose picture is only
    // what it mirrors (rt_surface_class.h paints_reflection - a mesh's class decides, so its instance's material). The raster's stages take the same texel
    // (gpu_vulkan/vulkan_draws.cpp, ff_shaders.cpp environment_texel). This one the first pass's (kPaintedReflection).
    std::array<float, 4> painted_reflection{};
    // (round PT-B - rt_surface_class.h) the least alpha of its texture's texels (0 - 1), as the device samples them
    // (RayTracing::texture_alpha): 1 untextured, 0 not known. With the vertex alpha it decides a blended surface's class.
    float least_texel_alpha = 0.0F;
    // (round CUTEDGE - rt_surface_class.h cut_by_texels) the share of its texels neither clear nor solid; 1 not known
    float partial_texels = 1.0F;
    float partial_tiles = 1.0F; // ... and of its tiles of 16 x 16 texels
};
inline constexpr uint32_t kMaskNone = 0;
inline constexpr uint32_t kMaskClear = 1;  // the reflection shows where the pass's alpha is 0
inline constexpr uint32_t kMaskOpaque = 2; // where it is 1

// Material::reflection_class's values (the reflection shaders' CLASS_*).
inline constexpr uint32_t kReflectShiny = 0; // car paint, a sheen: on a texture of no known kind the material table's lacquer
inline constexpr uint32_t kReflectWater = 1; // the sea, pools, puddles: 2% face-on, a mirror at grazing angles
inline constexpr uint32_t kReflectGlass = 2; // windows: the material table's glass (4% face-on, smooth)
// (added for the surface reflections) a surface (not water or glass) whose texture's kind says what it is made of (metal,
// tiles, stone, wood, paint - engine/gfx/material_kinds.h): its kind's F0 and roughness - never set on an rt::Material,
// only by the Vulkan material table (vulkan_rt_materials.h apply_kind)
inline constexpr uint32_t kReflectSurface = 3;
// (round SHINE - rt_surface_class.h reflection_class_on) a shine mask: an environment pass under a later pass that
// covers it by its alpha, on a surface every ray meets as opaque - not a window (nothing is behind it to see through),
// but a clear coat over the surface (the material table's lacquer: F0 of index 1.5, its roughness) as strong as the
// share the covering passes leave (reflectivity x the mask passes). Never set by render_pc's classification of a
// material alone: an instance takes it when its mesh's class isn't seen through (rt_record.cpp add_instance). Its
// specular is the surface's own lobe (vulkan_rt_scene.cpp hit_surface_at lays the coat on its material), so ReSTIR GI
// owns it where it runs - the reflections pass leaves it (Training's quarter pipe: the ramp's texture over a shine map,
// read as glass, mirrored the lamp-lit hall in place with one light sample a hit - square specks every frame).
inline constexpr uint32_t kReflectCoat = 4;
// Water's Fresnel reflectance face-on (Schlick's F0; index 1.33): the reflections' and the material table's (its
// MaterialRecord::f0 - gpu_vulkan/vulkan_rt_materials.h).
inline constexpr float kReflectWaterF0 = 0.02F;

// Material::reflection_mask's values (the shaders' MASK_*): how the environment pass is blended in by the pass before's
// texel alpha (a) - that pass is in mask_passes with kMaskClear / kMaskOpaque to match.
inline constexpr uint32_t kReflectEverywhere = 0;      // 1
inline constexpr uint32_t kReflectWhereBaseClear = 1;  // 1 - a (the environment pass's blend mode 13: lerped in where
                                                       // the base is clear)
inline constexpr uint32_t kReflectWhereBaseOpaque = 2; // a (blend mode 12: lerped in where the base is opaque)

// What was drawn this frame (R1): filled by render_pc between begin_frame_record and end_frame_record.
struct FrameRecord {
    uint64_t frame = 0;
    std::vector<Instance> instances;
    std::vector<Light> lights;
    std::vector<GameLight> game_lights; // (round SL) every light node's light, on or off, by owner
    std::vector<Camera> cameras;
    std::vector<ObjectLight> object_lights; // (the objects' shadows) Instance::light's
    // (path tracing, stage 3) What the processor wrote into the frame's geometry, as a key: the skinned meshes' poses
    // (engine/gfx/rt_poses.h - each one's bones hashed). The same key and the same instances: the same triangles.
    uint64_t poses_key = 0;
    std::vector<WaterSurface> water_surfaces; // (round WAVES) Instance::water's
    // (round MIST) The waves' clock: the game clock in seconds as the frame shows it (render_pc frame_interp
    // shown_game_clock_seconds - the water shader's and the sky's, ViewDrawn::game_seconds). Every ray that meets the
    // water reads the waves at this time.
    double water_seconds = 0.0;
};

inline constexpr uint32_t kAllMasks = 0xFF; // a ray that can hit every instance

// One ray traced through the scene the backend last built (R2: the automation channel's rtprobe - a check against the
// game's own collision): from `origin` along `direction` (any length) to `max_distance`. `traced` false: nothing to
// trace against (no backend, or no frame built yet).
// (round PT-B) A texture's first level's alpha, each texel decoded as the device samples it: its least (0 - 255), how
// many of its texels are below 255 - every one drawn with alpha 1 when known and none (opaque()).
struct TexelAlpha {
    bool known = false;
    uint32_t least = 0;
    uint32_t below = 0;
    uint32_t texels = 0;
    uint32_t below_half = 0; // (texels below 128: drawn below 1 even doubled)
    uint32_t partial = 0;    // (round CUTEDGE) texels neither clear nor solid (over a sixteenth, under fifteen)
    uint32_t tiles = 0;         // (round CUTEDGE) its tiles of 16 x 16 texels, and those whose mean alpha is neither
    uint32_t partial_tiles = 0;
    [[nodiscard]] bool opaque() const { return known && below == 0; }
};

struct ProbeRequest {
    std::array<float, 3> origin{};
    std::array<float, 3> direction{};
    float max_distance = 0.0F;
    uint32_t cull_mask = kAllMasks; // (added for R4's sun) the instance masks the ray can hit (the backend's)
    // (added by lighting round 4) the one lighting path's ray test: a cut-out (fence, foliage, grate) is hit only where
    // its material's alpha test passes - the ray goes on through its holes - and an object's cut-out not at all (the
    // relit level's rays: its light is the world's); false: every instance is solid wherever it is hit
    bool cutouts = false;
    // (round BAKEALB) the hit's albedo wanted (ProbeResult::albedo): the relit bounce's rays - what a hit reflects is its
    // material's albedo x the light it shows
    bool albedo = false;
};
struct ProbeResult {
    bool traced = false;
    bool hit = false;
    float distance = 0.0F;   // along the direction normalised
    uint32_t instance = 0;   // its index in the frame record's instances
    MaterialId material = 0; // the instance's
    MeshId mesh = 0;         // the instance's
    uint32_t primitive = 0;  // the triangle in the mesh (a strip's: counted along it)
    // (round PT-B) with `cutouts` (the one lighting path's test): the share of light the seen-through surfaces before
    // the hit - or the ray's end - let through (vulkan_rt_scene.h ray_light: the mean of its three channels); 1 without
    float seen_through = 1.0F;
    // (round BAKEALB) with `albedo` asked: the hit material's albedo at the hit (linear) - the renderers' own definition
    // (vulkan_rt_scene.h hit_albedo: the passes composed as the game composes them, at the texel the hit lands on),
    // before the light store's tint: what hit_surface's base_colour is with the tint 1 - where the hit has a store, held so
    // that it x the store's tint is at most 1 (vulkan_rt_scene.h hit_bounce_albedo: an albedo). A backend that reads no
    // materials (the checks' box tracers) answers 1 - a surface whose texture is white.
    std::array<float, 3> albedo{1.0F, 1.0F, 1.0F};
};

// A backend that traces rays (R2 on): meshes registered as they are made and released, materials likewise, then each
// frame's record - from which it builds the scene it traces (the TLAS) before the frame is drawn.
class RayTracing {
public:
    virtual ~RayTracing() = default;
    [[nodiscard]] virtual bool available() const = 0;
    virtual void add_mesh(MeshId mesh, const Geometry& geometry) = 0;
    virtual void remove_mesh(MeshId mesh) = 0;
    virtual void mesh_changed(MeshId mesh) = 0; // a dynamic mesh's vertices rewritten
    virtual void set_material(MaterialId material, const Material& surface) { (void)material, (void)surface; }
    virtual void remove_material(MaterialId material) { (void)material; }
    // (round PT-B - rt_surface_class.h) the alpha the texels of the texture's first level are drawn with (not known:
    // a render target, a format not read, no ray tracing)
    [[nodiscard]] virtual TexelAlpha texture_alpha(GpuTexture* texture) const
    {
        (void)texture;
        return {};
    }
    // The mean texel of the texture's first level (r, g, b, a; 0 - 1): the colour whose light is its texels' mean light
    // (Material::painted_reflection). Opaque black where it isn't known.
    [[nodiscard]] virtual std::array<float, 4> texture_mean(GpuTexture* texture) const
    {
        (void)texture;
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    virtual void begin_frame(const FrameRecord& record) = 0;
    // (R2) The ray through the last frame's scene, traced now (slow: the frame's work is finished first) - for tools,
    // not for frames.
    virtual ProbeResult probe(const ProbeRequest& ray)
    {
        (void)ray;
        return {};
    }
    // (the console's `rt probe` - the direct light's diagnosis) What the backend's own light passes take at `point` (a
    // world point): the clouds' shadow map's share there over the lighting state's mean, the light the shadows are cast
    // from - slow (the frame's work finished first), for tools. Empty: nothing to say.
    virtual std::string describe_light(const std::array<float, 3>& point)
    {
        (void)point;
        return {};
    }
    // (added for R4's sun) Many rays at once, as probe (slow the same way, but one wait for all of them): `results`
    // gets one answer per ray, in order.
    virtual void probe_many(std::span<const ProbeRequest> rays, std::vector<ProbeResult>* results)
    {
        results->clear();
        for (const ProbeRequest& ray : rays) {
            results->push_back(probe(ray));
        }
    }
    // (added for the relit mode's moving light - render_pc/rt_light_world.cpp) Many rays traced without a wait: recorded
    // into the frame being made, after its TLAS (between begin_frame and the frame's end), and answered once the device
    // has done that frame - a frame or two later. A ticket (0: not possible now - no scene, or one is in flight already:
    // probe_many then, or later); probe_ready gives the answers in order once they are there (true - empty when they were
    // lost: the scene gone) and forgets the ticket; probe_forget lets go of one not wanted any more. One in flight at a
    // time. A backend without it answers 0 (its callers trace with probe_many).
    virtual uint64_t probe_later(std::span<const ProbeRequest> rays)
    {
        (void)rays;
        return 0;
    }
    virtual bool probe_ready(uint64_t ticket, std::vector<ProbeResult>* results)
    {
        (void)ticket;
        results->clear();
        return true;
    }
    virtual void probe_forget(uint64_t ticket) { (void)ticket; }
    // (added by R1) A registered mesh's triangles now somewhere else (another of its buffers - a skinned mesh's
    // vertex buffers take turns -, buffers made again after a device reset, an edit): the same id, new geometry, and
    // its contents changed as mesh_changed says.
    virtual void update_mesh(MeshId mesh, const Geometry& geometry)
    {
        remove_mesh(mesh);
        add_mesh(mesh, geometry);
    }
    // (added by R1, for checks) Whether mesh_drawn is wanted: render_pc then reports every draw of a registered mesh in
    // the world's and the objects' passes (a world transform read back per draw: a backend leaves it false).
    [[nodiscard]] virtual bool wants_draws() const { return false; }
    virtual void mesh_drawn(MeshId mesh, const std::array<std::array<float, 4>, 3>& object_to_world)
    {
        (void)mesh, (void)object_to_world;
    }
    // (added by the first frame - docs/design/vulkan.md "The first frame after a load") A new world's first frame, after
    // its begin_frame (which recorded the builds of all its structures, ahead of whatever traces them): what is
    // remembered of the last world's frames is forgotten, before the baked sun is fitted and anything is traced.
    virtual void new_world() {}
    // (added by the first frame) Each frame after begin_frame (and the baked sun's fit, when one was made): what every
    // view of the frame shares made ready from the frame's sun before the first view is drawn (the Vulkan Gpu: the sky
    // model's table and the sun's light the effects read).
    virtual void prepare_frame() {}
    // (added by the light energy audit - docs/design/vulkan.md "Each light counted once") A world mesh's light stream:
    // the relit mode's parts of the light its vertex colours were written with (engine/gfx/rt_cel.h - five words a
    // vertex, vertex for vertex), or null: its colours are the bake's (or the game's) as they are. The passes that
    // light a pixel again (the shadows, the occlusion, the bounce, the lamps) read it where they hit the mesh, so each
    // part of its light has one owner. The buffer stays the caller's; it is given again (or null) before it is released.
    virtual void set_light_stream(MeshId mesh, GpuVertexBuffer* stream) { (void)mesh, (void)stream; }
    // (round SUBPIX) The texture a mesh's light store's emission is multiplied by where a ray hits it - its emission map
    // (rt_emission_map.h: linear, its levels the mean of the emission, read at the hit's level), or null: the mesh emits
    // nothing. The texture stays the caller's; it is given again (or null) before it is released.
    virtual void set_emission_map(MeshId mesh, GpuTexture* map) { (void)mesh, (void)map; }
};

// The installed backend (null: none - Direct3D 9, or no ray tracing on this device / off in the ini).
RayTracing* ray_tracing();
void set_ray_tracing(RayTracing* backend);

// The frame being recorded (render_pc writes it; ray_tracing()->begin_frame reads it).
FrameRecord& frame_record();

// Ids: a new mesh / material id each call (never 0, never reused while the game runs).
MeshId next_mesh_id();
MaterialId next_material_id();

// --- R4: screen-space effects over a viewport's opaque world -------------------------------------------------------

// A viewport's opaque world drawn: render_pc's draw_viewport calls opaque_view_drawn after the world's opaque meshes,
// the objects' opaque passes, the texture splats and projections, the imposters and the sky - before the transparent
// passes, the particles, the weather, the 2D. The colour and depth targets bound then hold what is drawn so far.
// (added by the volumetric fog) The level's distance fog as the device was told when the view was drawn: the game's
// linear range fog - over the distance from the eye d, f = (end - d) / (end - start) clamped to 0 - 1, and the colour
// becomes mix(fog colour, colour, f). `on` false: the level draws no fog.
struct ViewFog {
    bool on = false;
    float start = 0.0F;
    float end = 0.0F;
    std::array<float, 3> colour{}; // 0 - 1
};

struct ViewDrawn {
    Camera camera;                      // the world's camera (not the sky's, which sits at the origin)
    std::array<uint32_t, 4> rect{};     // the viewport in the target's pixels: x, y, width, height
    std::array<float, 2> depth_range{}; // the viewport's min / max z (0, 1)
    ViewFog fog;                        // (added by the volumetric fog)
    // (added by the sun's glare) The game's own bloom is on for this frame (a script's SetScreenEffects bloom: drawn
    // over the frame after the world - render_pc's screen effects): a bloom added by a listener leaves the frame's own
    // light alone then, so the two don't double up.
    bool game_bloom = false;
    // (added by the sky) The game clock (frame_clock::game_clock_time, in seconds): what moves with the game - the
    // clouds' drift - follows it, so a demo replays the same picture.
    double game_seconds = 0.0;
    // (added by the upscaler) The view drawn at a lower resolution, to be upscaled (set_view_scale below): `rect` is
    // where the world was drawn (its top-left part of the output), `output_rect` the viewport it is shown in - the same
    // as `rect` when the view isn't scaled. `jitter`: the sub-pixel offset the projection was drawn with this frame, in
    // pixels of `rect` (x right, y down; 0 when not jittered) - camera.projection includes it (the depth matches).
    std::array<uint32_t, 4> output_rect{};
    std::array<float, 2> jitter{};
    // (round RR1) render_pc drew this view as the scale asked (set_view_scale: the frame's one viewport - no split view,
    // no picture): the one view an upscaler takes. False: drawn whole and unjittered - no upscaler's view, and so not
    // Ray Reconstruction's (the light's own denoiser cleans it: gpu_vulkan/vulkan_denoise.h).
    bool scaled = false;
    // (the rain's and the snow's lens) `focus_known` / `focus_distance`: how far along the view (ahead of the camera,
    // positive) what the camera follows (the skater: focus_point below) is, in world units; not known when it isn't ahead
    // or the view isn't drawn from the camera that follows it.
    bool focus_known = false;
    float focus_distance = 0.0F;
    // (added by the fisheye lens - engine/gfx/fisheye_lens.h, set_view_lens below) This view's camera was widened for the
    // lens: `on`, the strength and rt_fisheye_circle it was fitted with, the original view's half angles' tangents (x
    // across, y down - before the widening), and the fit (fisheye::Fit: widen, reach, framed). `on` false: drawn as the
    // game made it - the lens pass leaves it alone (menus' front end, the level editor, split screen, pictures).
    struct Lens {
        bool on = false;
        float strength = 0.0F;
        float circle = 0.0F;
        std::array<float, 2> tangents{};
        float widen = 1.0F;
        float reach = 0.0F;
        bool framed = false;
    } lens;
};

// What listens (a backend's screen-space effect: the Vulkan Gpu's ray-traced sun shadows). Called on the thread that
// draws the frame, between the Gpu's draws.
class ViewListener {
public:
    virtual ~ViewListener() = default;
    // The viewport's world surfaces drawn - the scenes' opaque meshes and the later ones (from the first transparent
    // material on: roads and pavements drawn with a blended first pass among them), the objects and the sky - before
    // the particles and the weather: the passes that light, shadow or cover surfaces go here (the night colour /
    // shadows round: before, this came between the two groups and the later one was drawn over their result).
    virtual void opaque_drawn(const ViewDrawn& view) = 0;
    // The viewport's whole world drawn - its transparent passes, particles, weather, the sun's glare, the glows and
    // flashes too - before the 2D (the HUD, the menus, text): volumetric fog, then tone mapping, go here.
    virtual void world_drawn(const ViewDrawn& view) { (void)view; }
    // When this listener runs among the others, at both points: lower first (ViewOrder; equal: as added).
    [[nodiscard]] virtual int order() const { return 0; }
    // (added by the sky) While a backend draws the sky (sky_replacement().on): the viewport's sky backdrop drawn - the
    // world's opaque meshes, the objects', and behind them the sky scene's opaque meshes (its dome) - before the sky
    // scene's layers (its transparent meshes) and before opaque_drawn. `view` is the world's camera, as at opaque_drawn.
    virtual void sky_drawn(const ViewDrawn& view) { (void)view; }
    // (added by the upscaler) The viewport's world camera chosen, before anything of the view is drawn (its rect and
    // camera as ViewDrawn's; the world's passes follow).
    virtual void view_begins(const ViewDrawn& view) { (void)view; }
};
// The listeners' order (the effects build on each other: tone mapping needs every light added first).
namespace ViewOrder {
inline constexpr int kShadows = 100;    // R4: ray-traced sun shadows
inline constexpr int kOcclusion = 200;  // R5: ambient occlusion
inline constexpr int kIndirect = 300;   // global illumination (one bounce)
inline constexpr int kReflections = 400;
inline constexpr int kFog = 500;        // volumetric fog / light shafts (world_drawn)
inline constexpr int kSun = 600;        // (added by the sun's glare) the sun's disc, its rays and the bloom (world_drawn)
inline constexpr int kToneMapping = 972; // linear light -> the display (world_drawn; round F: after the upscaler
                                         // and the lens - which take linear light -, before the art styles)
inline constexpr int kSky = 50;          // (added by the sky) the atmosphere and the clouds (sky_drawn)
inline constexpr int kUpscale = 950;      // (added by the upscaler) the view's lower resolution up to its output_rect
inline constexpr int kMeter = 940;        // (round AE) the camera's meter on the scene's light as drawn - after every lit
                                          // pass, before the upscaler / denoiser (world_drawn)
inline constexpr int kStyle = 975;        // (added by the art style) the toon filter, at the output's size (world_drawn)
inline constexpr int kRain = 395;        // (added by the rain) the wet mask after the shading, before the reflections; the
                                         // drops and splashes before the fog (opaque_drawn, world_drawn)
inline constexpr int kSnow = 440;        // (added by the snow) the trails' layer over the shaded ground; its spray and the
                                         // falling snow before the fog (opaque_drawn, world_drawn)
inline constexpr int kCel = 960;          // (added by cel shading) the world's outlines, at the output's size (world_drawn)
inline constexpr int kLens = 970;          // (added by the fisheye lens) the warp, before the art style (world_drawn)
inline constexpr int kPathReference = 971; // (gpu_vulkan/vulkan_path_reference.h) `pt ref`'s picture: after the
                                             // lens, before the tone mapping (world_drawn)
inline constexpr int kDebugView = 990;     // (round FA) the lighting's debug views: the exposure held, the flicker heat
                                           // map over the finished picture (world_drawn)
inline constexpr int kSurfaceInputs = 60;   // (round V - gpu_vulkan/vulkan_surface_light.h) a view lit per surface: its
                                            // light inputs begun from the prepass's depth, before the shadows
inline constexpr int kSurfaceShading = 392; // ... its kept draws shaded with them: after the lamps (which write
                                            // the inputs), before the rain's wet mask and the reflections
inline constexpr int kLayerOne = 61;        // (round U1 LAYERS - gpu_vulkan/vulkan_front_layer.h) layer 1's G-buffer: the
                                            // nearest see-through surface's depth and tile list, before ReSTIR DI
inline constexpr int kFrontLayer = 391;     // (round FL - gpu_vulkan/vulkan_front_layer.h) the disc's light on layer 1 and its
                                            // mirror and what is behind (after ReSTIR GI's light list), before the shading
inline constexpr int kDenoise = 380;      // (round DENOISE - gpu_vulkan/vulkan_denoise.h) the light inputs denoised where
                                          // Ray Reconstruction doesn't: after ReSTIR GI, before the shading
inline constexpr int kDenoiseMotion = 951; // (round RR1) ... its view's motion begun where the upscaler didn't take the
                                           // view: view_begins, right after the upscaler's (kUpscale) has decided
inline constexpr int kLights = 350;       // (added by the night lighting) the lamps' light: after the bounce, before the
                                          // reflections (opaque_drawn) - gpu_vulkan/vulkan_rt_lights.h
} // namespace ViewOrder
void add_view_listener(ViewListener* listener);
void remove_view_listener(ViewListener* listener);
// Each listener told (render_pc; nothing happens when none listens).
void opaque_view_drawn(const ViewDrawn& view);
void world_view_drawn(const ViewDrawn& view);
void view_begins(const ViewDrawn& view); // (added by the upscaler)
// (round V - per-surface lighting) Whether render_pc is drawing a viewport's world surfaces and objects now (its
// scenes' meshes, the objects, the splats and projections - not the sky's): a backend that lights the world per surface
// keeps these draws for after the surfaces' visibility is known (gpu_vulkan/vulkan_surface_light.h). Set by
// draw_frame through rt_record::set_world_passes.
void set_world_surfaces_drawing(bool inside);
[[nodiscard]] bool world_surfaces_drawing();
// (NOT ORIGINAL - round FRONT) Whether render_pc is drawing the particles now (the particle systems' quads, inside the
// world's passes): a backend that lights the world per surface lights their alpha-blended draws as the see-through
// surfaces they are - by the front layer's light, their colour the material's (gpu_vulkan/vulkan_surface_light.h).
void set_particles_drawing(bool inside);
[[nodiscard]] bool particles_drawing();

// --- Upscaling (added by the upscaler round; the Vulkan Gpu's [Graphics] upscaler) ----------------------------------
// A backend that upscales asks for its views' world to be drawn smaller: render_pc then draws a viewport's world
// (everything up to world_view_drawn) into the top-left `scale` x `scale` part of its rectangle - ViewDrawn::rect - with
// the projection moved by `jitter` (pixels of that smaller rectangle, a new one each frame), and the listener at
// ViewOrder::kUpscale fills ViewDrawn::output_rect from it. The 2D is drawn after at the full size, as before. Only a
// view that is the frame's one viewport and isn't an editor's split view or picture is scaled. `on` false (the default,
// Direct3D 9): nothing changes.
struct ViewScale {
    bool on = false;
    float scale = 1.0F;              // 0.25 - 1 of the width and the height (1: native - jittered only, DLAA)
    std::array<float, 2> jitter{};   // the projection's offset this frame, in pixels of the scaled rectangle
};
void set_view_scale(const ViewScale& scale);
ViewScale view_scale();
// The rectangle `output` (x, y, width, height) drawn at `scale`: its top-left part, at least a pixel.
std::array<uint32_t, 4> scaled_rect(const std::array<uint32_t, 4>& output, float scale);
// The projection (D3D's row-vector layout) moved by `jitter` pixels of a `width` x `height` viewport: the clip-space x and
// y moved by 2 jitter / size (y down on the screen: up in clip space) times w.
void jitter_projection(std::array<std::array<float, 4>, 4>* projection, std::array<float, 2> jitter, uint32_t width,
                       uint32_t height);
// Whether any listens (render_pc skips filling a ViewDrawn when none does).
bool view_listened();

// (added by the fisheye lens - engine/gfx/fisheye_lens.h; the Vulkan Gpu's [Graphics] rt_style=fisheye) A backend that draws
// the lens asks for the game camera's field of view to be widened: render_pc then fits the lens to a view (fisheye::fit)
// and draws its world - the sky's pass and the culling too - with the tangents of its angles times Fit::widen, and fills
// ViewDrawn::lens. Only the window's one viewport, in a level (not the front end), without the level editor, a split
// view or a picture; a paused game keeps it (the world behind the pause menu as it was). `on` false (the default,
// Direct3D 9): nothing changes.
struct ViewLens {
    bool on = false;
    float strength = 0.0F; // 0 - 1 (fisheye_lens.h)
    float circle = 0.0F;   // rt_fisheye_circle, 0 - 1
};
void set_view_lens(const ViewLens& lens);
ViewLens view_lens();

// The point the game's camera follows (the skater camera's look-at, set each tick it
// places itself, with where it put the camera; world units). focus_point gives it while it was set lately (half a
// second: a camera that stopped following - a pause - leaves it stale) and only to the view drawn from that camera
// (round FOUNLOOK): `drawn_camera` within a couple of units of where the noting camera was put this tick or the last (a
// blended frame's camera lies between). Another camera showing the view - a cut-scene's, a goal's, the viewer's, a held
// one - while the skater camera keeps placing itself has no focus: its subject isn't the skater. Else false.
void note_focus_point(const std::array<float, 3>& point, const std::array<float, 3>& camera);
bool focus_point(std::array<float, 3>* point, const std::array<float, 3>& drawn_camera);

// --- The world's colour in floating point: the linear frame (added by the HDR round; round F) ----------------------
// While hdr_colour() is true (the Vulkan Gpu: always - rt_hdr retired) the targets the world is drawn into hold 16-bit
// floats (RGBA16F) of linear, scene-referred light (rt_display.h; the sky's unit): the back buffer (its
// format still reported as the settings' 8-bit one - copies and read-backs out of it converted), the full-size screen
// copies the world goes into while a blur or the bloom is on, [Graphics] msaa's scene surface and the game view's
// picture (render_pc asks for them through world_target_format). Values above 1 are kept there - light the effects add
// at opaque_drawn (R4 / R5, one-bounce light) and world_drawn (fog) - until the tone mapping (ViewOrder::kToneMapping,
// at world_drawn) brings the view to the display's 0 - 1 in place - the one encode; the 2D is drawn over that in the
// display's colours as before. The game's draws decode their display-referred colours where they write the world (the
// Vulkan Gpu's ff_shaders fragment_linear_output). False (the default, Direct3D 9): 8-bit targets of the game's own
// display-referred colours, every value clipped to 0 - 1 by each draw as the original's.
bool hdr_colour();
void set_hdr_colour(bool on); // (the backend, when it makes its device; before render_pc makes its targets)
// `format` (a Direct3D 9 colour format) for a target the world is drawn into: A8R8G8B8 / X8R8G8B8 as
// gpu_value::kFormatA16B16G16R16F / kFormatX16B16G16R16F while hdr_colour(), else unchanged.
uint32_t world_target_format(uint32_t format);

// (added for R4's sun) A sun set by hand - the console's `rt sun <x> <y> <z>` (toward the sun, any length), `rt sun
// off` - used by the shadow pass instead of the one it finds itself. Null / false: none set.
void set_sun_override(const std::array<float, 3>* toward_sun);
bool sun_override(std::array<float, 3>* toward_sun);

// (added for R4's sun) The sun the level's lighting was baked with, found from the bake itself (rt_sun.h: the
// direction whose ray-traced shadows best match the world's baked vertex colours) - the game's own directional lights
// light the skater and the objects and are the same in every level, not the level's sun. `scene` counts the fits (a new
// value: a new level's answer); `found` false with a fit made: the bake shows no sun (an indoor level) - no sun
// shadows there.
struct BakedSun {
    uint64_t scene = 0;     // 0: no fit yet for the world now loaded
    bool found = false;
    std::array<float, 3> toward{}; // toward the sun, normalised
    float confidence = 0.0F;       // the fit's correlation (0 - 1)
    // (lighting round A: the agreement grid - where the bake's shadows agreed with the traced ones - is retired with the
    // shadows' old "over the bake" model; a relit level has none of the bake's light left to agree with)
    // (added by the sun's glare) The level's ground height (world y): low among its upward faces (rt_sun.h
    // kGroundShare) - the haze thickens toward it. ground_known false: none found.
    float ground = 0.0F;
    bool ground_known = false;
    // (added by the street air) The level's street level (world y): the middle of its upward faces' heights (rt_sun.h
    // kStreetShare) - where most of what is skated on lies; the street air lies over it. street_known false: none
    // found (the ground stands for it).
    float street = 0.0F;
    bool street_known = false;
    // (lighting round A2) the search's candidates - its best, then the coarse set's next best apart from it and from
    // each other (rt_sun.h kSunCandidates): toward x, y, z and the score. The relit bake picks the baked sun among them
    // by its own fit (render_pc/draft/relit_bake.cpp); not kept in the level's data.
    std::vector<std::array<float, 4>> candidates;
};
void set_baked_sun(BakedSun sun);
const BakedSun& baked_sun();

// (added by the sun's glare) The sun's light as a sky model gives it (engine/gfx/rt_sky.h; the Vulkan Gpu's
// [Graphics] rt_sky_model, or rt_sun_colour set by hand): `on` false - none given (every effect lights with a white sun,
// as before). Colours display-referred as the game's (1 its white): `colour` the sun's (its brightest channel 1: warm
// when low, white high), `sky` the sky's light overhead. Effects may tint their sunlight by `colour` (the one-bounce
// light does).
struct SunLight {
    bool on = false;
    std::array<float, 3> toward{};               // toward the sun, normalised (the baked sun's, or the override's)
    std::array<float, 3> colour{1.0F, 1.0F, 1.0F};
    std::array<float, 3> sky{};
};
void set_sun_light(const SunLight& light);
SunLight sun_light();

// (added by the sun's glare) Whether a backend draws the sun itself this frame (the Vulkan Gpu's [Graphics] rt_sun: its
// disc, glare and rays): render_pc then leaves out the original's sun sprite, its corona and the lens flare (the flare's
// screen elements hidden). False (the default, Direct3D 9): the original's sun drawn as always.
void set_sun_glare_replaced(bool replaced);
bool sun_glare_replaced();

// (added for the skater's shadow) Whether a backend's shadow pass casts the objects' shadows - the skater's, the peds',
// the vehicles' - from the sun this frame (the Vulkan Gpu's [Graphics] rt_shadows with rt_shadow_objects, a pass drawn):
// the objects' own shadows (engine/objects/shadow_component: the peds' blobs; render_pc/shadow_base: the skater's
// projected one, neither drawn into its texture nor onto the ground) are then hidden. False (the default, Direct3D 9, no sun in the level, the pass off): the original's shadows drawn as always.
void set_object_shadows_replaced(bool replaced);
bool object_shadows_replaced();

// (added by the sun's glare) Where the game shows its sun (render_pc: the sun sprite's direction from the camera - a
// level's SetSun / InitSun, the time of day -, toward it, normalised; told each viewport whether it is drawn or
// replaced): the sun the player sees, which needn't be the baked one the level's lighting was made with. Null / false:
// the game shows none.
void set_game_sun(const std::array<float, 3>* toward_sun);
bool game_sun(std::array<float, 3>* toward_sun);

// --- (added by the scene's sun) one sun for every effect - [Graphics] rt_sun_source -----------------------------------
// The shadows, the bounce light, the fog's shafts and haze, the drawn sun (its disc, glare, rays, bloom), the sky model
// and the clouds, the relit mode and the objects' turned lights all ask scene_sun() which sun lights the scene, so they
// agree. Which one it is (rt_sun.h resolve_scene_sun has the rules):
//   - the console's `rt sun x y z` (set_sun_override) above everything;
//   - kGame: the sun the game shows (game_sun - the level's SetSun / InitSun) where the relit mode relights
//     the level by it (render_pc/rt_relit_world says so through set_sun_relight); else - the relit mode can't (no model,
//     the level opted out), the level's entry asks for its baked sun ("sun": "level" in rt_relit_levels.json), the game
//     shows no sun or one lower than kMinGameSunDegrees - the baked sun;
//   - kLevel (the default - docs/design/vulkan.md "One sun for every effect" has why): the baked sun (BakedSun:
//     fitted from the level's vertex colours);
//   - kFixed: rt_sun_source=x,y,z or heading,elevation (an experiment; relit relights by it as by the game's).
//   - (added by the time of day - rt_daylight.h) the clock's light (the sun, the moon at night) while [Graphics] tod
//     isn't level, once the relit mode relights the level - above kGame and kLevel, below the override and kFixed.
// A level whose bake shows no sun (indoors) has none, whatever the choice: it keeps its bake (no sun shadows, no shafts).
enum class SunSource : uint8_t { kLevel, kFixed };
struct SunChoice {
    SunSource source = SunSource::kLevel;
    std::array<float, 3> fixed{}; // kFixed's direction (toward the sun)
};
void set_sun_choice(const SunChoice& choice);
SunChoice sun_choice();
// What the relit mode says about the level now (render_pc/rt_relit_world, each frame it runs).
struct SunRelight {
    bool relights = false;         // the level is relit (a model found, not opted out): another sun can light it
};
// (the console's `rt probe <across> <down>` - devtools reaches render_pc through it) What the picture shows at a point:
// render_pc/rt_record.h describe_screen_point, set by render_pc while ray tracing records frames; none: a line saying so.
// (round TRAIN) `solid`: the first surface that isn't seen through or adding light (the one under a light cone or a
// sheet - `rt probe solid <across> <down>`).
using ScreenProbe = std::string (*)(float across, float down, bool solid);
void set_screen_probe(ScreenProbe probe);
[[nodiscard]] std::string screen_probe(float across, float down, bool solid = false);
void set_sun_relight(const SunRelight& relight);
SunRelight sun_relight();
enum class SunOrigin : uint8_t {
    kNone,     // the bake shows no sun (indoors): no sun effects
    kWaiting,  // the level's baked sun not fitted yet
    kOverride, // the console's
    kLevel,    // the baked sun
    kFixed,    // rt_sun_source=x,y,z / heading,elevation
    kClock,    // (added by the time of day) the clock's sun or moon (rt_daylight.h DayLight::light)
};
struct SceneSun {
    SunOrigin origin = SunOrigin::kNone;
    std::array<float, 3> toward{}; // normalised (when found)
    uint64_t serial = 0;           // (scene_sun) a new number each time the direction or the origin changes
    [[nodiscard]] bool found() const
    {
        return origin == SunOrigin::kOverride || origin == SunOrigin::kLevel ||
               origin == SunOrigin::kFixed || origin == SunOrigin::kClock;
    }
};
SceneSun scene_sun();
// The sun the relit mode lights by: scene_sun() as if the level were relit (relit asks before it says it relights).
SceneSun relit_target_sun();
const char* sun_origin_name(SunOrigin origin);
// The effects that light by the sun, each noting the sun it used last (the console's `rt sun` lists them; the checks
// compare them): all hold the same direction.
enum class SunUser : uint8_t { kShadows, kBounce, kFog, kDrawnSun, kSky, kRelit, kCount };
const char* sun_user_name(SunUser user);
struct SunUsed {
    bool noted = false; // the effect asked since the last clear
    bool have = false;  // ... and had a sun
    std::array<float, 3> toward{};
};
void note_sun_used(SunUser user, bool have, const std::array<float, 3>& toward);
SunUsed sun_used(SunUser user);
void clear_sun_used();

// --- (added by the sky) a sky drawn by the backend - the Vulkan Gpu's [Graphics] rt_sky ------------------------------
// While `on`, render_pc's draw_viewport tells the listeners (sky_view_drawn -> ViewListener::sky_drawn), who draw the sky
// over the pixels nothing of the world covers (the depth's far value), then draws of the sky scene only its scenery
// (render_pc/sky_scenery.h, engine/gfx/sky_parts.h: mountains, a skyline, a tree line - not its painted dome, glows or
// cloud cards, which the listeners' sky replaces) over it. Off (the default, Direct3D 9): the sky drawn as always, no
// call.
struct SkyReplacement {
    bool on = false;
};
void set_sky_replacement(const SkyReplacement& replacement);
SkyReplacement sky_replacement();
void sky_view_drawn(const ViewDrawn& view);

// (added by the sky) The level's own sky as it looks: while sky_capture_wanted(), render_pc draws the sky scene's meshes
// (its backdrop and its layers) once per sky scene into a texture from the origin in six directions - kSkyCaptureFaces, a 90-degree square
// view each, laid out 3 across and 2 down (face i at column i % 3, row i / 3), face_size pixels a side, cleared to
// `clear` (the background colour) where the backdrop draws nothing - and hands it over (set_sky_capture). The texture
// stays valid until the next capture (a new serial). What a backend's sky is matched to.
struct SkyCaptureFace {
    std::array<float, 3> forward{}; // the face's centre direction (world, y up)
    std::array<float, 3> up{};      // the direction toward the face's top edge
};
inline constexpr std::array<SkyCaptureFace, 6> kSkyCaptureFaces{{
    {.forward = {1.0F, 0.0F, 0.0F}, .up = {0.0F, 1.0F, 0.0F}},
    {.forward = {-1.0F, 0.0F, 0.0F}, .up = {0.0F, 1.0F, 0.0F}},
    {.forward = {0.0F, 0.0F, 1.0F}, .up = {0.0F, 1.0F, 0.0F}},
    {.forward = {0.0F, 0.0F, -1.0F}, .up = {0.0F, 1.0F, 0.0F}},
    {.forward = {0.0F, 1.0F, 0.0F}, .up = {0.0F, 0.0F, -1.0F}},
    {.forward = {0.0F, -1.0F, 0.0F}, .up = {0.0F, 0.0F, 1.0F}},
}};
struct SkyCapture {
    GpuTexture* texture = nullptr; // A8R8G8B8, 3 x face_size by 2 x face_size; null: none
    uint32_t face_size = 0;
    uint64_t serial = 0;           // a new value per capture (0: none yet)
    uint32_t scene = 0;            // the sky scene's checksum
    std::array<float, 3> clear{};  // the colour where the backdrop drew nothing (0 - 1)
};
void set_sky_capture_wanted(bool wanted);
bool sky_capture_wanted();
void set_sky_capture(const SkyCapture& capture);
SkyCapture sky_capture();

// --- (added by the split comparison) two sets of settings, one each side of a divider ------------------------------
// [Graphics] compare_split (devtools/compare_split.h): the first viewport drawn twice, its left part with the effects'
// settings A and its right part with B (render::graphics_options::compare_*) - each view a crop of the whole viewport's
// projection (crop_clip_space), so every pass sees its side's rectangle and keeps its own per-rectangle history.
// While settings_swap() is true, a backend's settings set again are such a swap between the two sides: the histories,
// matches and caches made for a side are kept (each side's view has its own) - nothing starts again.
void set_settings_swap(bool swapping);
bool settings_swap();
// The depth targets made samplable for the effects although none of the effects on now samples them: side B turns on
// one that side A has off. Read when a backend makes its depth targets - set before them (compare_split=1 from the
// start), it is in effect from the first frame; set later, once they are made again (the window resized, a restart).
void set_depth_sampling_wanted(bool wanted);
bool depth_sampling_wanted();

// The clip-space scale and offset that crop a projection to `part` (x, y, width, height - 0..1 of the viewport, y down):
// x' = x * scale_x + w * offset_x, y' = y * scale_y + w * offset_y - {scale_x, scale_y, offset_x, offset_y}. The part's
// square of normalised device coordinates becomes the whole -1..1 (D3D's: x right, y up).
[[nodiscard]] inline std::array<float, 4> crop_clip_space(const std::array<float, 4>& part)
{
    const double width = std::get<2>(part) > 0.0F ? static_cast<double>(std::get<2>(part)) : 1.0;
    const double height = std::get<3>(part) > 0.0F ? static_cast<double>(std::get<3>(part)) : 1.0;
    const double centre_x = (2.0 * static_cast<double>(std::get<0>(part))) + width - 1.0;
    const double centre_y = 1.0 - (2.0 * static_cast<double>(std::get<1>(part))) - height;
    return {static_cast<float>(1.0 / width), static_cast<float>(1.0 / height), static_cast<float>(-centre_x / width),
            static_cast<float>(-centre_y / height)};
}

} // namespace render::rt
