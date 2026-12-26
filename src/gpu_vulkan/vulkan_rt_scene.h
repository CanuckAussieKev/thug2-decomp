#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>
#include <volk.h>

#include "engine/gfx/rt_scene.h"

// NOT ORIGINAL - ray tracing's scene on Vulkan (vulkan_rt_scene.cpp; docs/design/vulkan.md, R2): the acceleration
// structures render::rt::RayTracing (engine/gfx/rt_scene.h) is given meshes and frames for.
//   - A bottom-level structure (BLAS) per mesh, built from the buffers the Gpu draws from (their addresses: with ray
//     tracing on, every vertex and index buffer is made usable as a build input - vulkan_gpu.cpp). Strips become
//     lists in an index buffer of the scene's own (triangle i of the strip is primitive i, degenerate joins kept, so
//     a primitive id counts the mesh's triangles as drawn). Static meshes are built once, then compacted when the
//     build's submission has run; dynamic ones (Geometry::dynamic) are built to be updated: mesh_changed() refits
//     them at the next begin_frame (rebuilt every so many refits, as refits wear the tree).
//   - The top-level structure (TLAS) of each frame, built in begin_frame from the frame record's instances: one per
//     frame in flight (a frame's is left alone until that frame has run), rebuilt each frame - an empty scene is a
//     TLAS of no instances, so a valid handle exists from the first begin_frame on.
//     Each built TLAS is handed to the shadow pass (rt_shadows_set_scene_locked, vulkan_rt_shadows.h); none when the
//     build fails or the scene is released.
// Builds are recorded into the frame's stream (vulkan_frames.h) outside a rendering pass, in batches sharing one
// scratch buffer per frame in flight, after a barrier that makes the buffers' uploads and the processor's writes
// visible to them. Released structures are destroyed once the frames that may use them have finished (round GF: retired
// to the frame - vulkan_frames.h -, as a frame's TLAS names its BLASes and its geometry table names buffers by address
// for all of its passes, even after a read-back finished it part-way).
// Materials (set_material / remove_material) go to the material table (Backend::materials, vulkan_rt_materials.h), whose
// changes begin_frame makes visible first. Installed (render::rt::set_ray_tracing) when the device was made with ray
// tracing (Context::ray_tracing_enabled) and [Graphics] ray_tracing is on, by create_device_objects; released with the
// device's objects - and (round LIVELOOK) installed / released while the game runs when ray_tracing changes
// (gpu_vulkan.h set_ray_tracing_running: the look switched live).
namespace render::vulkan {

struct Backend;

// An instance's mask (VkAccelerationStructureInstanceKHR::mask), one bit from its InstanceFlags - what R4's shadow rays
// pick by (a ray query's cull mask; 0xFF: everything): kMaskWorld (0x01, vulkan_rt_shadows.h) casts a shadow, opaque,
// not an object; kMaskObjects (0x02) the same for kObject (the skater, peds, vehicles); and:
inline constexpr uint32_t kMaskAlphaTested = 0x04; // casts a shadow, kAlphaTested (also a cut-out kTransparent one)
inline constexpr uint32_t kMaskNoShadow = 0x80;    // kTransparent (not cut out), or no kCastsShadow: no solid caster -
                                                   // the seen-through surfaces every light ray takes its share through
                                                   // (round PT-B: ray_light, rt_surface_class.h kSeenThrough)
inline constexpr uint32_t kMaskAddsLight = 0x40;   // (round PT-B) kAddsLight: no surface for a light ray (light passes it
                                                   // whole); only a path's rays and the camera's probes ask for it
// (round PG) rt::kDrawnApart, solid or cut out (by its alpha, as kMaskAlphaTested): the clutter's items, the particles,
// the billboards - drawn by passes of their own after the ray-traced lighting, so in the light rays' and the secondary
// rays' masks (the sun's and the lamps' shadows, the occlusion, the bounce, the reflected rays, the fog's light, the path
// tracer) and never in a camera ray's (their pixels aren't in the depth the passes read). A seen-through one is
// kMaskNoShadow as any other (with the instance flag: seen_through takes it when the ray's mask has kMaskDrawnApart;
// drawn_kept never), an added one kMaskAddsLight.
inline constexpr uint32_t kMaskDrawnApart = 0x08;
// (round GLAZING) rt::kLightOnly: a light file's seal (render_pc/rt_openings.h) - a light ray's occluder and surface, never a
// camera ray's or a reflection's. Every light ray's visibility (ray_blocked - the one light ray, ray_light) adds it to any
// mask that asks for the world (kMaskWorld / kMaskAlphaTested); the passes that find a light path's next surface (ReSTIR
// GI's and the path tracer's bounces) ask for it in their masks.
inline constexpr uint32_t kMaskLightOnly = 0x10;
// An instance's custom index is its material id (rayQueryGetIntersectionInstanceCustomIndexEXT), 24 bits; its
// instance index (rayQueryGetIntersectionInstanceIdEXT) its place in the frame record's instances. Instances flagged
// kOpaque are forced opaque, the others forced non-opaque (a query sees them as candidates: alpha, R3); back faces are
// never culled.

// The scene the effects trace against (R4, R5): the current frame's TLAS.
//   tlas / address: valid from the first begin_frame until the backend is released; null / 0 before. Built in the
//   stream at begin_frame (outside a pass) and followed by a barrier from the build
//   (VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR) to the
//   fragment, compute and later build stages' VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR: a ray query recorded into
//   the stream after begin_frame needs nothing more. A handle stays usable for the frame it was handed out in (the
//   next begin_frame may return another - each frame in flight has its own; grown TLASes are retired, not destroyed at
//   once). Ask again each frame after begin_frame.
struct SceneView {
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    uint32_t instances = 0; // in it (0: an empty scene - every ray misses)
    uint64_t frame = 0;     // the frame record's
    // (added by R5's reflections) the frame's geometry table (below: its frame constants - GeometryFrame, round PACE -
    // then a GeometryRecord per instance, in the order of the frame record's instances - bind it as a storage buffer beside the TLAS, for the frame it was handed out in)
    // and how many of its instances have a reflective material (rt::Material::reflectivity above 0)
    VkBuffer geometry = VK_NULL_HANDLE;
    VkDeviceSize geometry_bytes = 0;
    uint32_t reflective_instances = 0;
    // (path tracing, stage 1) the TLAS's instances (VkAccelerationStructureInstanceKHR, 64 bytes each in the frame
    // record's order - its first 48 bytes the object-to-world rows, x' = row . (x, y, z, 1)) as a device address, for a
    // shader that needs an instance's transform without a hit (a light's triangle sampled)
    VkDeviceAddress instances_address = 0;
    // (round NOBIAS3) What a scan of the instances' triangles reads besides the record's instances, as keys over the
    // world's instances (the objects come and go): live_key which are built (and their triangle counts - the scan's places), light_key which of them read the relit world's
    // light store (its stream given - the store's emission is read through it). A list of the emitters made before a
    // mesh was built or its stream given never saw its triangles: New Orleans' list kept 319 of the level's 584 emitting
    // triangles all session (made in the level's first frames, while its streams were still being given).
    uint64_t live_key = 0;
    uint64_t light_key = 0;
};
// (path tracing, stage 1) The current frame's instances' triangle counts, in the frame record's order (0: not built) -
// the primitives a shader may ask hit_vertices for. The caller holds the lock.
void scene_instance_triangles(const Backend& state, std::vector<uint32_t>* out);

// (added by R5's reflections) Where a hit's triangle is, for a shader that shades what a ray hit: per instance of the
// frame (its rayQueryGetIntersectionInstanceIdEXT), the buffers it was built from as device addresses (read by
// GL_EXT_buffer_reference) and the vertex's layout - a strip's corners are the scene's own 32-bit list (triangle i of
// the strip is primitive i, its odd ones turned back round, as the BLAS has them). Written by the processor at
// begin_frame (the buffers' current memory, which the frame's submission then keeps); 104 bytes, scalar layout.
struct GeometryRecord {
    std::array<uint32_t, 2> vertex_address{}; // the vertex buffer's start (low, high word)
    std::array<uint32_t, 2> index_address{};  // the index buffer's start (0: not indexed - corner = primitive x 3 + k)
    uint32_t vertex_offset = 0;               // bytes from vertex_address to the first vertex
    uint32_t stride = 0;
    uint32_t position_offset = 0; // bytes into a vertex: three floats
    uint32_t uv_offset = 0;       // two floats (with kGeometryUv)
    uint32_t colour_offset = 0;   // A8R8G8B8 (with kGeometryColour)
    uint32_t index_offset = 0;    // bytes from index_address to the first index
    uint32_t flags = 0;           // kGeometry*
    uint32_t instance_flags = 0;  // the instance's rt::InstanceFlag
    uint32_t normal_offset = 0;   // (added for the skater's smooth shading) three floats (with kGeometryNormal)
    // (added by the light energy audit) the mesh's light stream (rt::RayTracing::set_light_stream: rt_cel.h's words,
    // kStoreBytes a vertex from its start - with kGeometryLight; engine/gfx/light_store.h)
    std::array<uint32_t, 2> light_address{};
    // (the one lighting path - the objects' shadows) its object's lights (rt::ObjectLight: kObjectLightFloats floats,
    // the frame's own buffer - with kGeometryObjectLight)
    std::array<uint32_t, 2> object_light_address{};
    // (round GF - bounds) what may be read through the addresses: the mesh's triangles (a primitive past them is not
    // followed), the vertices its vertex buffer holds from vertex_offset (a corner past them is not read), and the
    // vertices its light stream holds (with kGeometryLight)
    uint32_t triangles = 0;
    uint32_t vertices = 0;
    uint32_t light_vertices = 0;
    // (round SUBPIX) the material table's slot of the mesh's emission map (rt::RayTracing::set_emission_map - engine/gfx/
    // rt_emission_map.h), what its light store's emission is multiplied by (0: none - it emits nothing)
    uint32_t emission_slot = 0;
    // (round WAVES) its water body's waves (rt::WaterSurface: kWaterSurfaceFloats floats, the frame's own buffer - with
    // kGeometryWater)
    std::array<uint32_t, 2> water_address{};
    // (round RAMP1) the shading normals of a mesh without normals in its vertices (rt::Geometry::normal_stream: three
    // floats a vertex from its start - with kGeometryNormalStream) and the vertices the stream holds
    std::array<uint32_t, 2> normal_address{};
    uint32_t normal_vertices = 0;
};
inline constexpr std::size_t kGeometryRecordBytes = 104;
static_assert(sizeof(GeometryRecord) == kGeometryRecordBytes);
// (round PACE - the frame's constants, out of the rows) What a geometry table holds before its first record: the frame's
// values every record's reader shares - `light_exposure`, what a light stream's light is multiplied by where it is read
// (the frame's pre-exposure, rt_daylight.h frame_pre_exposure; round L - the physical light store). In a row it changed
// every relit row each frame; here the rows stay as made (round PERSIST's kept rows written only where they changed).
struct GeometryFrame {
    float light_exposure = 0.0F;
    std::array<float, 3> unused{};
};
inline constexpr std::size_t kGeometryFrameBytes = 16;
static_assert(sizeof(GeometryFrame) == kGeometryFrameBytes);
// A geometry table's bytes for `records` records (at least one - an empty table is still bound): its frame constants
// and the records.
constexpr VkDeviceSize geometry_table_bytes(uint32_t records)
{
    return kGeometryFrameBytes + (static_cast<VkDeviceSize>(records > 0 ? records : 1) * kGeometryRecordBytes);
}
inline constexpr uint32_t kGeometryLive = 1U << 0;    // its mesh is built (else every other field is 0)
inline constexpr uint32_t kGeometryIndex32 = 1U << 1; // 32-bit indices (else 16-bit)
inline constexpr uint32_t kGeometryUv = 1U << 2;
inline constexpr uint32_t kGeometryColour = 1U << 3;
inline constexpr uint32_t kGeometryNormal = 1U << 4; // (added for the skater's smooth shading) the vertex normals
inline constexpr uint32_t kGeometryLight = 1U << 5;  // (added by the light energy audit) the light stream
inline constexpr uint32_t kGeometryObjectLight = 1U << 6; // (the objects' shadows) its object's lights
inline constexpr uint32_t kGeometryWater = 1U << 7;       // (round WAVES) its water body's waves
// (bits 8 - 11: the texture coordinate sets - kGeometryUvSetsShift)
inline constexpr uint32_t kGeometryNormalStream = 1U << 12; // (round RAMP1) its normals a stream of their own
// (round WAVES) A water body's waves as the shaders read them: rt::WaterSurface's slopes, speeds, sea (four each), the
// wind's way (two), the rain's share and a zero; (round MIST) then the waves' clock (the frame record's water_seconds),
// 1 when the ripple texture is in the material table's kWaterRipplesSlot, the rain's rings' cell (0: no rain) and a zero.
inline constexpr std::size_t kWaterSurfaceFloats = 20;
// (the objects' shadows) An object's lights as the shaders read them: rt::ObjectLight's seven colours / directions,
// three floats each, in its order; then (round O) its `linear` (1 or 0) and two zeros.
inline constexpr std::size_t kObjectLightFloats = 24;
// (added for the reflections' masks) bits 8 - 11: the texture coordinate sets from uv_offset (rt::Geometry::uv_sets,
// those within the stride; at least 1 with kGeometryUv)
inline constexpr uint32_t kGeometryUvSetsShift = 8;
inline constexpr uint32_t kGeometryUvSetsMask = 0xF;

// The GLSL for the table (after `#version 460`; `#define THUG2_GEOMETRY_SET n` / `THUG2_GEOMETRY_BINDING n` first to
// bind it somewhere other than set 0, binding 7). It enables GL_EXT_buffer_reference(_uvec2) and GL_EXT_scalar_block_layout and
// declares:
//   struct GeometryRecord { ... };   GeometryRecord geometry_record(uint instance)  (past the end: not live)
//   bool geometry_triangle(GeometryRecord g, uint primitive, out uvec3 corners) - (round GF) a live record's triangle's
//        corners; false when the primitive is past its triangles or a corner past its vertices (nothing to read there)
//   bool geometry_light_corners(GeometryRecord g, uvec3 corners) - (round GF) every corner within its light stream
//   struct HitVertices { vec3 position[3]; vec2 uv[3]; vec4 colour[3]; uint flags; };
//   bool hit_vertices(uint instance, uint primitive, out HitVertices v)  - false when the instance isn't live; a mesh
//        without texture coordinates / colours gives (0, 0) / (1, 1, 1, 1) - the colour's 128 is 1.0 x 128 / 255
//   vec2 hit_uv(HitVertices v, vec2 barycentrics), vec4 hit_colour(HitVertices v, vec2 barycentrics)
//   vec2 hit_uv_set(uint instance, uint primitive, vec2 barycentrics, uint set) - texture coordinate set `set` at the
//        hit (a material's pass n reads set n); a set the mesh hasn't: set 0 (no coordinates at all: (0, 0))
//   bool hit_normal(uint instance, uint primitive, vec2 barycentrics, out vec3 normal) - (added for the skater's smooth
//        shading) the vertex normals blended at the hit, the object's (not normalised); false when the mesh has none
//   struct ObjectLight { vec3 ambient; vec3 key; vec3 key_direction; vec3 fill; vec3 fill_direction; vec3 local;
//        vec3 local_direction; bool linear; } - (round O) `linear`: the light store's linear light in the global unit
//        (render_pc/pc_lights.h OneLightSent), else the game's display-referred lights
//   bool hit_object_light(uint instance, out ObjectLight l) - (the objects' shadows) the lights the instance's object
//        is lit by (rt::ObjectLight); false when the record has none
//   vec3 object_light_with(ObjectLight l, vec3 normal, float seen) - the light a surface of the object facing `normal`
//        (the world's, unit) takes with the sun's visibility `seen` on its key light: ambient + key x N.L x seen +
//        fill x N.L + local x N.L, each N.L toward where its light comes from (Direct3D's lighting; at least 0)
// The positions are the object's (rayQueryGetIntersectionObjectToWorldEXT takes them to the world).
std::string_view scene_geometry_glsl();
// (the one lighting path's rays) Every ray that asks whether light gets through - the sun's shadows, the bounce light's
// rays and its sun rays, the ambient occlusion's, the lamps' shadow rays - takes the cut-out casters (fences, foliage,
// grates, a cannon's spoked wheels: kMaskAlphaTested, their instances not forced opaque) by their alpha, the same test
// the game's draw makes, so light goes through their holes everywhere. After scene_geometry_glsl and material_glsl
// (vulkan_rt_materials.h), with the TLAS bound as `u_scene`:
//   bool ray_blocked(uint mask, vec3 origin, vec3 direction, float reach) - blocked before `reach` by an instance `mask`
//        picks: an opaque one wherever it is hit, an alpha-tested one only where its material's alpha test passes at the
//        hit (a hit whose vertices can't be read counts as solid)
// (path tracing, stage 3) How a ray meets a blended surface, from its material's first pass (never per object):
//   struct HitBlend { uint kind; float coverage; vec3 tint; };
//   HitBlend hit_blend(uint instance, uint primitive, uint id, vec2 barycentrics) - HIT_SOLID (not kTransparent),
//        HIT_COVERAGE (an alpha blend: a surface over `coverage` - the drawn alpha), HIT_GLASS (seen through, glass
//        class: `coverage` painted, the rest a thin pane), HIT_FILTER (a multiply: the light behind x `tint`), HIT_ADDED
//        (add / subtract / brighten: light passes, its emission added)
//   float hit_glass_reflectance(float cos_theta) - a thin pane's Fresnel share (Schlick, the material table's glass F0)
//   vec3 hit_blend_transmittance(HitBlend b, float cos_theta) - the expected light a shadow ray takes through it.
// (round CW) The surface the per-surface lighting's prepass keeps at a pixel (vulkan_surface_light.h):
//   bool drawn_kept(uint instance, uint primitive, uint id, vec2 barycentrics) - an opaque / cut-out one by its alpha
//        test, a blended one (HIT_COVERAGE / HIT_GLASS) at least half opaque, never a filter or an added one
//   bool trace_drawn_layered(... the same, out bool layered, out layer_instance, layer_primitive, layer_id,
//        layer_barycentrics, layer_world) - (round BAKEALB) and the blended world layer lying on the surface it found
//   bool trace_drawn(vec3 origin, vec3 dir, float reach, float expected, out instance, primitive, id, barycentrics, t,
//        to_world) - the nearest such surface along a camera ray, every drawn instance (RAY_DRAWN 0x87) asked; (round
//        DECAL) a blended world one lying on the solid surface behind it (within RAY_LAYER_LIFT - ff_key.h kLayerLift -
//        along its own normal: layer_gap) is that surface's material layer, unless the pixel's depth (`expected`, its
//        distance; negative: unknown) is the blended one's own (a layer that writes depth, kept by the prepass)
//   float layer_gap(uint instance, uint primitive, mat4x3 to_world, vec3 dir, float t, float t_behind) - how far a
//        triangle met at t lies from the point at t_behind along its own normal
//   bool depth_triangle(uint mask, vec3 eye, vec3 dir, float expected, out instance, primitive, id, barycentrics, t,
//        to_world) - (round PANES) the triangle the depth's point lies on: the instances `mask` picks (not the passes apart)
//        candidate within the depth's match (1 unit + 2 % of `expected`) of the distance, the nearest it - whatever
//        drawn_kept decides (the raster decided the surface it drew); false: none there (a surface without a ray copy)
//   bool camera_face(vec3 eye, vec3 here, out vec3 face) - (round SHEETS) the geometric normal (world, unit, toward the
//        eye) of the triangle at the depth's point `here` (round PANES: depth_triangle); false where none lies there.
//        The one normal of every pass that starts rays from the camera's surface (sun shadows, lamps, occlusion,
//        bounce) - never the neighbouring depths' (a 1 - 2 pixel strip took its background's)
// (round PT-B - one light ray: engine/gfx/rt_surface_class.h) Every light ray's visibility:
//   vec3 seen_through(uint mask, vec3 origin, vec3 dir, float reach) - what the seen-through instances (0x80) of the
//        kinds `mask` picks (world 0x01 / 0x04, objects 0x02) let through before `reach`: their hit_blend_transmittance
//        multiplied, whatever their order (the caller has found nothing solid there); (round DECAL) a blended world layer
//        lying on the ray's own surface (within RAY_LAYER_LIFT of the origin along its normal) lets it all through - it
//        is that surface's material, laid in its albedo
//        (round MIST) a water surface it crosses by the waves' facet there (water_surface_facet), not the flat mesh's
//   vec3 ray_light(uint mask, vec3 origin, vec3 direction, float reach) - 0 when ray_blocked, else seen_through
//   bool ray_seen_leaving(uint mask, vec3 origin, vec3 face, vec3 direction, float reach) - (round GI) whether
//        ray_light_leaving is above 0, without the glass's Fresnel or the waves' facet (they can't make it 0)
// (round MIST - one water surface for every ray: water_shader.h water_waves_glsl and the rain's rings are in it)
//   bool water_surface_normal(uint instance, vec3 x, out vec3 n) - the waves' normal (world, up) at world point x of a
//        water instance (its row's GEOMETRY_WATER record: its body's swell, the ripples from the material table's
//        WATER_RIPPLES_SLOT, the rain's rings, at the record's clock) at full detail; false: no waves known (flat)
//   vec3 water_surface_facet(uint instance, vec3 position, vec3 normal, vec3 dir) - the normal a ray along `dir` crossing
//        the water's mesh (normal `normal`) at `position` meets, facing the ray: the waves' where the mesh faces up
//        (smoothstep(0.82, 0.94) - the water shader's), seen from below their underside; a facet turned away the plane's
//   float ray_light_share(...) - the same as one share (the mean of the three channels), for a pass that keeps one
std::string_view cutout_rays_glsl();
// (path tracing, stage 1 - P1: one hit surface) What every ray that shades its hit reads there, from one function: after
// material_glsl (vulkan_rt_materials.h), scene_geometry_glsl, rt_display.h's kDisplayTransferGlsl and rt_brdf.h's
// brdf_glsl():
//   struct HitSurface { vec3 position; vec3 normal; vec3 shading_normal; vec3 base_colour; BrdfMaterial material;
//                       uint kind; float alpha; bool cut_out; vec3 emitted; uint origin; float area; bool hidden; };
//   bool hit_surface(uint instance, uint primitive, uint id, vec2 barycentrics, mat4x3 object_to_world, vec3 direction,
//                    out HitSurface s)   - false when the instance isn't live (no vertices to read)
//   bool hit_surface_at(... the same, HitCone cone, out HitSurface s) - (round BAKEALB) a camera ray's: its base colour
//                    at the raster's mips (hit_texel_at with the cone); hit_surface is it with no_cone()
//   bool camera_surface(vec3 eye, vec3 dir, float reach, float expected, HitCone cone, out uint instance, out uint
//                    primitive, out uint id, out vec2 barycentrics, out float t, out mat4x3 to_world, out HitSurface h) -
//                    (round BAKEALB - one layer set) a camera ray's surface: trace_drawn's (false when none, or not at
//                    `expected` - its depth), its passes at the cone's levels, the blended world layer lying on it
//                    (trace_drawn_layered) laid over its material by the layer's drawn alpha - the raster's DBuffer rule
//   - position: the hit (world); normal: the triangle's, unit, turned toward where the ray came from (-direction);
//     shading_normal: the mesh's vertex normals blended there (same side) where it has them, else `normal`; area: the
//     triangle's (world units^2 - a light sample's pdf);
//   - base_colour: linear - the material's albedo (round MATALB, every origin alike): its texel x its material's colour,
//     decoded, x its calibration toward its kind's measured range (vulkan_rt_materials.h material_albedo); never the
//     store's tint or the vertex colours (the original's light);
//   - material: the light model's (rt_brdf.h) - with a surface map, F0 the material table's for the map's kind
//     (MaterialRecord::f0) and roughness the map's at the hit, the detail kind's where it replaces it; a metal's
//     (HIT_KIND_METAL: F0 at least kHitMetalF0) F0 its base colour, no diffuse; without a map the table's painted
//     surface (rt_material_table.h kPainted);
//   - alpha: the texel's x the material's; cut_out: the material's alpha test rejects it there (the ray goes on);
//   - emitted: the radiance the surface sends itself, in the light store's global unit (NOT pre-exposed): the store's
//     emit word x the texel (the lamp's texture) - on a lamp drawn in a texture only its lamp texels (their brightest
//     channel past rt_lights.h kTexelBright, as the world's draws show it); 0 elsewhere;
//   - hidden: the light store hides the mesh (the bake's shadows drawn as geometry, the original's light cards).
//   bool hit_emission(uint instance, uint primitive, uint id, vec2 barycentrics, out vec3 emitted) - (round PT4b) the
//     same `emitted` alone (no normals, no material - a light sample's own emission, ReSTIR DI's target at every
//     candidate); false where hit_surface would say cut_out or hidden, or the instance isn't live
//   bool hit_emission_of(uint instance, uint primitive, uint id, vec2 barycentrics, HitVertices v, out vec3 emitted) -
//     (round PERF2) the same with the triangle's corners already read (hit_vertices): the texel read once
// How a ray meets a blended surface (hit_blend) is cutout_rays_glsl's: it goes before this.
std::string_view hit_surface_glsl();
// (round BAKEALB - one albedo definition) hit_surface_glsl's first part, alone (the ray probe's: no BRDF): after
// material_glsl, scene_geometry_glsl and kDisplayTransferGlsl -
//   vec4 hit_composed_colour(uint instance, uint primitive, uint id, vec2 barycentrics, vec2 uv, float vertex_alpha) -
//        the material's passes composed at the hit (material_colour, each layer at its uv set)
//   struct HitCone { vec3 origin; vec3 dx; vec3 dy; float bias; float most_anisotropy; }; HitCone no_cone() - a camera
//        ray's footprint (its neighbouring pixels' rays, the raster's level bias and anisotropy); no_cone: none
//   vec3 hit_texel_at(... the same, vec3 a, vec3 b, vec3 c, HitCone cone) - that colour decoded (linear) - what a lamp
//        drawn in it emits by; with a cone (the triangle's world corners) each pass at its texture's level for the pixel
//        (ray differentials: the raster's mip); without, the most detailed
//   vec3 hit_albedo_at(... the same) - (round MATALB) the material's albedo: hit_texel_at calibrated (material_albedo) -
//        hit_surface's base_colour
//   vec3 hit_albedo(uint instance, uint primitive, uint id, vec2 barycentrics) - the same without a cone, its uv and
//        vertex alpha read (0 where the instance isn't live)
//   bool hit_store(...) - the light store at the hit (hit_surface's, below)
std::string_view hit_albedo_glsl();
// (round VEIL) GLSL: an emitting triangle's faces - EMITTER_FRONT_SIGN (rt_scene.h kFrontFaceSign) and
//   float emitter_cos(float sides, vec3 across, vec3 toward) - the cosine it sends `toward` with (|cos| two-sided, its
//   front's one-sided). hit_surface_glsl holds it; alone it needs no scene table (the forward pass's lamps - ff_shaders.cpp).
std::string_view emitter_faces_glsl();
inline constexpr float kHitMetalF0 = 0.2F; // (a surface map's F0 at least this: a metal - the reflections' HIT_METAL_F0)
// The caller holds the backend's lock.
SceneView current_scene(const Backend& state);

// Made / released with the device's objects (vulkan_gpu.cpp; the caller holds the lock): installs / uninstalls the
// RayTracing and logs whether ray tracing is on, on which device, or why not.
void create_ray_tracing(Backend& state);
void release_ray_tracing(Backend& state);
// (round LIVELOOK) Ray tracing running on the device now: the device was made with it (it always is where it has it -
// Choices::ray_tracing) and it is installed ([Graphics] ray_tracing on: set_ray_tracing_running). The one question a
// pass asks before it runs; what is made with the device (layouts, usages, the material table) asks the context.
[[nodiscard]] bool ray_tracing_running(const Backend& state);
// (round STILL) Every temporal state the frame keeps from the frames before - the effects' and the fog's histories, the
// sky's, ReSTIR DI's and GI's reservoirs (and the radiance cache), the front layer's light and reservoirs, the upscaler's
// history - started again, as at a fresh start: a new world (settle), a lighting cut, the display made again (a
// setting changed while the game runs - vulkan_gpu_context.cpp reset). The caller holds the lock.
void restart_temporal_state_locked(Backend& state);
// (round LD2b - the checks') The same, and the light passes' random sequences started again - ReSTIR DI's and GI's frame
// counts and pool seed, the radiance cache, light_sequence_frame -: the frames drawn next take the random numbers of a
// fresh start, so two renders of one scene, each after it, are the same to the bit. The caller holds the lock.
void restart_light_sequence_locked(Backend& state);
// The frame's number in the light passes' sequence (the frame serial since the last restart_light_sequence_locked; the
// serial itself until one): what a pass seeds its per-frame random numbers with in place of the serial.
[[nodiscard]] uint32_t light_sequence_frame(const Backend& state);
// (round GF) One of the Gpu's buffers destroyed (vulkan_gpu.cpp destroy_buffer; the caller holds the lock): the meshes
// built from it and the light streams given as it are forgotten now (logged - their owners release them first), so no
// later frame takes another buffer made at the same address for it.
struct Buffer;
void rt_scene_buffer_released_locked(Backend& state, const Buffer* buffer);
// (round PERSIST) One of the Gpu's buffers made (vulkan_gpu.cpp make_buffer; the caller holds the lock): a kept geometry
// row that named a buffer not live then is made again (a row's buffers are found live or not when it is made).
void rt_scene_buffer_made_locked();
// The usage a buffer the Gpu draws from also needs (vulkan_gpu.cpp's make_buffer): device addresses and build input
// when ray tracing is on, else none.
VkBufferUsageFlags ray_tracing_buffer_usage(const Backend& state);

// Rays traced now through the current TLAS (a compute shader with ray queries, each ray's cull mask its own; the
// frame's work finished first, then the dispatch run and waited for): the checks', rtprobe's and the relit level's
// (render::rt::RayTracing::probe_many). Every instance is taken as solid, unless the ray asks for the cut-outs: then the
// one lighting path's test (cutout_rays_glsl's) - an alpha-tested instance hit only where its material's alpha test
// passes at the hit, and an object's not at all. Takes the lock.
inline constexpr uint32_t kMaskEverything = 0xFF; // (a cull mask that sees every instance)
struct TracedRay {
    std::array<float, 3> origin{};
    std::array<float, 3> direction{}; // (any length: distances are in its units, t)
    float t_min = 0.0F;
    float t_max = 0.0F;
    uint32_t cull_mask = kMaskEverything; // the instances it can hit (their masks: above)
    bool cutouts = false;                 // (added by lighting round 4) the cut-outs by their alpha
    bool albedo = false;                  // (round BAKEALB) the hit's albedo wanted (TracedHit::albedo)
};
struct TracedHit {
    bool hit = false;
    float t = 0.0F;
    uint32_t instance = 0;     // its index in the frame record's instances
    uint32_t custom_index = 0; // the instance's material id
    uint32_t primitive = 0;    // the triangle in the mesh
    std::array<float, 2> barycentrics{};
    bool front_face = false;
    float seen_through = 1.0F; // (round PT-B) a ray with the cut-outs: rt::ProbeResult::seen_through
    std::array<float, 3> albedo{1.0F, 1.0F, 1.0F}; // (round BAKEALB) with `albedo` asked: rt::ProbeResult::albedo
};
enum class TraceResult : uint8_t { kTraced, kNoRayTracing, kNoScene, kFailed };
TraceResult trace_rays_now(std::span<const TracedRay> rays, std::vector<TracedHit>* hits);

// Counts for the log and the checks.
struct SceneStats {
    uint32_t meshes = 0;          // registered
    uint32_t built = 0;           // with a BLAS
    uint32_t compacted = 0;       // of them compacted
    uint32_t dynamic = 0;
    uint32_t refused = 0;         // registered but not buildable (logged once each)
    uint64_t blas_bytes = 0;      // the BLASes' buffers
    uint64_t built_bytes = 0;     // what the compacted ones took before
    uint64_t tlas_bytes = 0;      // every frame's TLAS buffers and instance buffers
    uint64_t scratch_bytes = 0;   // the scratch buffers
    uint64_t builds = 0;          // BLAS builds recorded, ever
    uint64_t refits = 0;          // updates recorded, ever
    uint64_t tlas_builds = 0;
    // why the builds were asked for, ever: a mesh registered (or registered again), its geometry replaced
    // (update_mesh with other triangles), a static mesh's vertices rewritten (mesh_changed - never a colour-only write)
    uint64_t asked_new = 0;
    uint64_t asked_geometry = 0;
    uint64_t asked_written = 0;
    uint64_t rebuilt_after_refits = 0; // a dynamic mesh built again once kRefitsBeforeRebuild refits had worn it
    uint32_t last_instances = 0;  // in the last TLAS
    // (round GF) the Gpu's buffers destroyed while the scene still named them (their owner released the buffer first):
    // the meshes left out and the light streams taken back then
    uint64_t released_first_meshes = 0;
    uint64_t released_first_streams = 0;
    uint32_t retired_pending = 0; // structures and buffers waiting for their submissions
    // (round PERSIST) the geometry rows, ever: made (a mesh's inputs changed, or first seen), kept from a frame before,
    // and with SceneRowsMode::kCheck those kept made again too and compared (differing: not the same bytes - or a slot's
    // instances or rows, as written where they changed, not the frame's every byte)
    uint64_t rows_made = 0;
    uint64_t rows_kept = 0;
    uint64_t rows_checked = 0;
    uint64_t rows_differing = 0;
    uint64_t rows_generations = 0; // times the scene's row inputs changed (rows_generation moved on)
    // ... and the bytes of the frames' instances and rows, and of them those written into their slot's buffers (the
    // rest held there already)
    uint64_t instance_bytes = 0;
    uint64_t instance_bytes_written = 0;
    uint64_t rows_bytes = 0;
    uint64_t rows_bytes_written = 0;
};
SceneStats scene_stats(); // takes the lock

// (round PERSIST) The geometry rows kept from frame to frame (the persistent scene, vulkan_rt_scene.cpp write_instances):
// kOff makes every row each frame (as before), kOn (the default) keeps a row while its inputs are the same, kCheck keeps
// them and makes each kept one again as well, counting those that differ (SceneStats::rows_differing - the checks').
// Takes the lock.
enum class SceneRowsMode : uint8_t { kOff, kOn, kCheck };
void set_scene_rows(SceneRowsMode mode);

// (round OM - the checks') A mesh's opacity micromap (vulkan_rt_micromaps.h): its level (4^level micro-triangles a
// triangle), triangles, material and mode (MicromapMode's number), and its states read back - 2 bits a micro-triangle,
// each triangle's from word triangle x 4^level / 16 (the frame's work finished first). False without one, or without
// opacity micromaps on the device. Takes the lock.
struct MicromapView {
    uint32_t level = 0;
    uint32_t triangles = 0;
    uint32_t material = 0;
    uint32_t mode = 0;
    std::vector<uint32_t> words;
};
bool scene_micromap(rt::MeshId mesh, MicromapView* out);
// Whether the device was made with opacity micromaps (and they are on).
bool scene_micromaps_on();

} // namespace render::vulkan
