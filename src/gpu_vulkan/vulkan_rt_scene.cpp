// NOT ORIGINAL - ray tracing's scene on Vulkan: the BLASes, the TLAS per frame, the probe (vulkan_rt_scene.h).
#include "gpu_vulkan/vulkan_rt_scene.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/gpu_markers.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/rain.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_coverage.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_material_table.h"
#include "engine/gfx/draft/rt_relit.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_surface_class.h"
#include "engine/gfx/rt_volume_light.h"
#include "engine/gfx/rt_world_paint.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/glsl_compiler.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_materials.h"
#include "gpu_vulkan/vulkan_rt_micromaps.h"
#include "gpu_vulkan/vulkan_rt_effects.h"
#include "gpu_vulkan/vulkan_rt_fog.h"
#include "gpu_vulkan/vulkan_rt_shadows.h"
#include "gpu_vulkan/vulkan_denoise.h"
#include "gpu_vulkan/vulkan_front_layer.h"
#include "gpu_vulkan/vulkan_layer_tiles.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_path_reference.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "gpu_vulkan/vulkan_restir_gi.h"
#include "gpu_vulkan/vulkan_cel_draw.h"
#include "gpu_vulkan/vulkan_rt_sky.h"
#include "gpu_vulkan/vulkan_rt_sky_pass.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "gpu_vulkan/vulkan_frames.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_water.h"
#include "gpu_vulkan/water_shader.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

namespace rt = render::rt;

constexpr uint32_t kRefitsBeforeRebuild = 32;                      // a dynamic mesh rebuilt after this many refits
constexpr VkDeviceSize kScratchBatchBytes = 64ULL * 1024 * 1024;  // the scratch a batch of builds shares, at most
constexpr uint32_t kCompactionQueries = 1024;                      // compacted-size queries in flight, at most
constexpr uint32_t kLeastInstances = 64;                           // a frame's TLAS made for at least this many
constexpr uint32_t kCustomIndexMask = 0xFFFFFFU;                   // (24 bits)
constexpr VkDeviceSize kInstanceAlignment = 16;                    // instance data's address
constexpr uint32_t kPositionBytes = 12;                            // three floats
constexpr uint32_t kFloatBytes = 4;
constexpr uint32_t kStripCorners = 2;                              // a strip's triangles: its indices less two
constexpr uint32_t kListCorners = 3;
constexpr double kLogSeconds = 10.0;                               // the scene's line, at most this often
constexpr double kMegabyte = 1024.0 * 1024.0;
constexpr uint64_t kBudgetBytes = 1024ULL * 1024 * 1024;         // logged once when the structures pass it
constexpr uint32_t kProbeGroup = 64;                               // the probe shader's local size
constexpr uint32_t kIndex32Bytes = 4;
constexpr uint32_t kIndex16Bytes = 2;
constexpr uint64_t kNoQuery = ~0ULL;
constexpr float kLeastAlphaRef = (1.0F / 255.0F) + 1.0e-6F; // an alpha test against at most this rejects nothing drawn

// (R5's reflections) The geometry table's GLSL (vulkan_rt_scene.h, scene_geometry_glsl). Every read is a word at a
// 4-byte boundary (a 16-bit index: its word's half); the buffers' starts are aligned at least that much.
constexpr std::string_view kGeometryGlsl = R"(#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#ifndef THUG2_GEOMETRY_SET
#define THUG2_GEOMETRY_SET 0
#endif
#ifndef THUG2_GEOMETRY_BINDING
#define THUG2_GEOMETRY_BINDING 7
#endif
struct GeometryRecord {
    uvec2 vertex_address;
    uvec2 index_address;
    uint vertex_offset;
    uint stride;
    uint position_offset;
    uint uv_offset;
    uint colour_offset;
    uint index_offset;
    uint flags;
    uint instance_flags;
    uint normal_offset;
    uvec2 light_address;
    uvec2 object_light_address;
    uint triangles;
    uint vertices;
    uint light_vertices;
    uint emission_slot;
    uvec2 water_address;
    uvec2 normal_address;
    uint normal_vertices;
};
// (round BIND) THUG2_GEOMETRY_ADDRESS (a uvec2 expression) and THUG2_GEOMETRY_COUNT: the table read by its device address
// (a pass with no binding for it - the forward pass's draws), else its binding.
// (round PACE) The table starts with the frame's constants (GeometryFrame: x the frame's pre-exposure, what the light
// stores' physical light is multiplied by where it is read - GEOMETRY_LIGHT_EXPOSURE), then a record per instance.
#ifdef THUG2_GEOMETRY_ADDRESS
layout(buffer_reference, buffer_reference_align = 4, scalar) readonly buffer GeometryTable {
    vec4 frame;
    GeometryRecord records[];
};
#define geometry_records (GeometryTable(THUG2_GEOMETRY_ADDRESS).records)
#define GEOMETRY_RECORD_COUNT (THUG2_GEOMETRY_COUNT)
#define GEOMETRY_LIGHT_EXPOSURE (GeometryTable(THUG2_GEOMETRY_ADDRESS).frame.x)
#else
layout(set = THUG2_GEOMETRY_SET, binding = THUG2_GEOMETRY_BINDING, scalar) readonly buffer GeometryRecords {
    vec4 geometry_frame;
    GeometryRecord geometry_records[];
};
#define GEOMETRY_RECORD_COUNT uint(geometry_records.length())
#define GEOMETRY_LIGHT_EXPOSURE (geometry_frame.x)
#endif
layout(buffer_reference, buffer_reference_align = 4, scalar) readonly buffer GeometryWords { uint words[]; };
const uint GEOMETRY_LIVE = 1u;
const uint GEOMETRY_INDEX32 = 2u;
const uint GEOMETRY_UV = 4u;
const uint GEOMETRY_COLOUR = 8u;
const uint GEOMETRY_NORMAL = 16u;
const uint GEOMETRY_LIGHT = 32u;
const uint GEOMETRY_OBJECT_LIGHT = 64u;
const uint GEOMETRY_WATER = 128u;
const uint GEOMETRY_NORMAL_STREAM = 4096u;
GeometryRecord geometry_record(uint instance)
{
    if (instance >= GEOMETRY_RECORD_COUNT) {
        return GeometryRecord(uvec2(0u), uvec2(0u), 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, uvec2(0u), uvec2(0u), 0u, 0u,
                              0u, 0u, uvec2(0u), uvec2(0u), 0u);
    }
    return geometry_records[instance];
}
uint geometry_word(uvec2 address, uint byte_offset)
{
    return GeometryWords(address).words[byte_offset >> 2];
}
uint geometry_corner(GeometryRecord g, uint primitive, uint k)
{
    uint at = primitive * 3u + k;
    if (g.index_address == uvec2(0u)) {
        return at;
    }
    if ((g.flags & GEOMETRY_INDEX32) != 0u) {
        return geometry_word(g.index_address, g.index_offset + at * 4u);
    }
    uint byte_offset = g.index_offset + at * 2u;
    uint word = geometry_word(g.index_address, byte_offset & ~3u);
    return (byte_offset & 2u) != 0u ? (word >> 16) : (word & 0xFFFFu);
}
float geometry_float(GeometryRecord g, uint vertex, uint offset)
{
    return uintBitsToFloat(geometry_word(g.vertex_address, g.vertex_offset + vertex * g.stride + offset));
}
// (round GF - bounds) A live record's triangle: its three corners, read only where the record says they are - the
// primitive within its triangles (the index buffer holds those), each corner within its vertex buffer's vertices.
bool geometry_triangle(GeometryRecord g, uint primitive, out uvec3 corners)
{
    corners = uvec3(0u);
    if ((g.flags & GEOMETRY_LIVE) == 0u || primitive >= g.triangles) {
        return false;
    }
    corners = uvec3(geometry_corner(g, primitive, 0u), geometry_corner(g, primitive, 1u),
                    geometry_corner(g, primitive, 2u));
    return all(lessThan(corners, uvec3(g.vertices)));
}
// (round GF - bounds) Every corner within the record's light stream.
bool geometry_light_corners(GeometryRecord g, uvec3 corners)
{
    return (g.flags & GEOMETRY_LIGHT) != 0u && all(lessThan(corners, uvec3(g.light_vertices)));
}
struct HitVertices {
    vec3 position[3];
    vec2 uv[3];
    vec4 colour[3];
    uint flags;
};
bool hit_vertices(uint instance, uint primitive, out HitVertices v)
{
    GeometryRecord g = geometry_record(instance);
    v.flags = g.flags;
    for (uint k = 0u; k < 3u; ++k) {
        v.position[k] = vec3(0.0);
        v.uv[k] = vec2(0.0);
        v.colour[k] = vec4(1.0);
    }
    uvec3 corners;
    if (!geometry_triangle(g, primitive, corners)) {
        return false;
    }
    for (uint k = 0u; k < 3u; ++k) {
        uint corner = corners[k];
        v.position[k] = vec3(geometry_float(g, corner, g.position_offset), geometry_float(g, corner, g.position_offset + 4u),
                             geometry_float(g, corner, g.position_offset + 8u));
        if ((g.flags & GEOMETRY_UV) != 0u) {
            v.uv[k] = vec2(geometry_float(g, corner, g.uv_offset), geometry_float(g, corner, g.uv_offset + 4u));
        }
        if ((g.flags & GEOMETRY_COLOUR) != 0u) {
            uint c = geometry_word(g.vertex_address, g.vertex_offset + corner * g.stride + g.colour_offset);
            v.colour[k] = vec4(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u), float(c >> 24)) / 255.0;
        }
    }
    return true;
}
vec2 hit_uv(HitVertices v, vec2 barycentrics)
{
    return v.uv[0] * (1.0 - barycentrics.x - barycentrics.y) + v.uv[1] * barycentrics.x + v.uv[2] * barycentrics.y;
}
vec2 hit_uv_set(uint instance, uint primitive, vec2 barycentrics, uint set)
{
    GeometryRecord g = geometry_record(instance);
    uvec3 corners;
    if ((g.flags & GEOMETRY_UV) == 0u || !geometry_triangle(g, primitive, corners)) {
        return vec2(0.0);
    }
    uint offset = g.uv_offset + (set < ((g.flags >> 8) & 15u) ? set * 8u : 0u);
    float weights[3] = float[3](1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    vec2 uv = vec2(0.0);
    for (uint k = 0u; k < 3u; ++k) {
        uint corner = corners[k];
        uv += vec2(geometry_float(g, corner, offset), geometry_float(g, corner, offset + 4u)) * weights[k];
    }
    return uv;
}
// (round RR4) a triangle's corners' normals as the mesh has them (its own space) - false: the mesh has none
bool hit_corner_normals(uint instance, uint primitive, out vec3 normals[3])
{
    GeometryRecord g = geometry_record(instance);
    normals[0] = vec3(0.0);
    normals[1] = vec3(0.0);
    normals[2] = vec3(0.0);
    uvec3 corners;
    if ((g.flags & (GEOMETRY_NORMAL | GEOMETRY_NORMAL_STREAM)) == 0u || !geometry_triangle(g, primitive, corners)) {
        return false;
    }
    // (round RAMP1) a mesh without normals in its vertices: the ones its geometry describes, from their own stream (a
    // corner past it, or one in no group - a zero normal: the mesh has none there, the triangle's own is used)
    if ((g.flags & GEOMETRY_NORMAL) == 0u) {
        if (!all(lessThan(corners, uvec3(g.normal_vertices)))) {
            return false;
        }
        for (uint k = 0u; k < 3u; ++k) {
            uint at = corners[k] * 12u;
            normals[k] = vec3(uintBitsToFloat(geometry_word(g.normal_address, at)),
                              uintBitsToFloat(geometry_word(g.normal_address, at + 4u)),
                              uintBitsToFloat(geometry_word(g.normal_address, at + 8u)));
            if (dot(normals[k], normals[k]) < 0.25) {
                normals[0] = vec3(0.0);
                normals[1] = vec3(0.0);
                normals[2] = vec3(0.0);
                return false;
            }
        }
        return true;
    }
    for (uint k = 0u; k < 3u; ++k) {
        uint corner = corners[k];
        normals[k] = vec3(geometry_float(g, corner, g.normal_offset), geometry_float(g, corner, g.normal_offset + 4u),
                          geometry_float(g, corner, g.normal_offset + 8u));
    }
    return true;
}
bool hit_normal(uint instance, uint primitive, vec2 barycentrics, out vec3 normal)
{
    vec3 normals[3];
    normal = vec3(0.0);
    if (!hit_corner_normals(instance, primitive, normals)) {
        return false;
    }
    float weights[3] = float[3](1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    for (uint k = 0u; k < 3u; ++k) {
        normal += normals[k] * weights[k];
    }
    return true;
}
vec4 hit_colour(HitVertices v, vec2 barycentrics)
{
    return v.colour[0] * (1.0 - barycentrics.x - barycentrics.y) + v.colour[1] * barycentrics.x +
           v.colour[2] * barycentrics.y;
}
// The light store at the hit, as stored (the global unit - not x the frame's pre-exposure): the emission,
// the lamp-texel code when the emission is a lamp drawn in a texture (the flags' blue - rt_lights.h lamp_texel_code; 0:
// the whole surface emits), whether the mesh is hidden (the flags' alpha 128). False: no store there (none, or an
// animated vertex). (engine/gfx/light_store.h: kStoreBytes a vertex - the flags, the emission, the paint.)
bool hit_store(uint instance, uint primitive, vec2 barycentrics, out vec3 emit, out uint texels, out bool hidden)
{
    GeometryRecord g = geometry_record(instance);
    emit = vec3(0.0);
    texels = 0u;
    hidden = false;
    uvec3 corners;
    if (!geometry_triangle(g, primitive, corners) || !geometry_light_corners(g, corners)) {
        return false;
    }
    float weights[3] = float[3](1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    for (uint k = 0u; k < 3u; ++k) {
        uint at = corners[k] * LIGHT_STORE_BYTES;
        uint flag_word = geometry_word(g.light_address, at);
        vec4 flags = unpackUnorm4x8(flag_word).zyxw;
        if (flags.a < 0.25) {
            return false; // (an animated vertex: the game's colour, no store)
        }
        if (flags.a < 0.75) {
            hidden = true;
        }
        texels = max(texels, flag_word & 255u); // (B, G, R, A in memory: blue the low byte)
        emit += stored_light(geometry_word(g.light_address, at + 4u)) * weights[k];
    }
    return true;
}
// (the objects' shadows) The lights an object is lit by (rt::ObjectLight, three floats a part in its order).
struct ObjectLight {
    vec3 ambient;
    vec3 key;
    vec3 key_direction;
    vec3 fill;
    vec3 fill_direction;
    vec3 local;
    vec3 local_direction;
    bool linear;
};
vec3 object_light_part(uvec2 address, uint part)
{
    uint at = part * 12u;
    return vec3(uintBitsToFloat(geometry_word(address, at)), uintBitsToFloat(geometry_word(address, at + 4u)),
                uintBitsToFloat(geometry_word(address, at + 8u)));
}
bool hit_object_light(uint instance, out ObjectLight l)
{
    GeometryRecord g = geometry_record(instance);
    l = ObjectLight(vec3(0.0), vec3(0.0), vec3(0.0, -1.0, 0.0), vec3(0.0), vec3(0.0, -1.0, 0.0), vec3(0.0),
                    vec3(0.0, -1.0, 0.0), false);
    if ((g.flags & GEOMETRY_LIVE) == 0u || (g.flags & GEOMETRY_OBJECT_LIGHT) == 0u) {
        return false;
    }
    l.ambient = object_light_part(g.object_light_address, 0u);
    l.key = object_light_part(g.object_light_address, 1u);
    l.key_direction = object_light_part(g.object_light_address, 2u);
    l.fill = object_light_part(g.object_light_address, 3u);
    l.fill_direction = object_light_part(g.object_light_address, 4u);
    l.local = object_light_part(g.object_light_address, 5u);
    l.local_direction = object_light_part(g.object_light_address, 6u);
    l.linear = object_light_part(g.object_light_address, 7u).x > 0.5;
    return true;
}
float object_n_dot_l(vec3 normal, vec3 travel)
{
    float length_of = length(travel);
    return length_of > 1e-6 ? max(dot(normal, -travel / length_of), 0.0) : 0.0;
}
vec3 object_light_with(ObjectLight l, vec3 normal, float seen)
{
    return max(l.ambient + l.key * (object_n_dot_l(normal, l.key_direction) * seen) +
               l.fill * object_n_dot_l(normal, l.fill_direction) + l.local * object_n_dot_l(normal, l.local_direction),
               vec3(0.0));
}
)";

// The device's address of a buffer.
VkDeviceAddress address_of(VkDevice device, VkBuffer buffer)
{
    const VkBufferDeviceAddressInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = buffer};
    return vkGetBufferDeviceAddress(device, &info);
}

// (round CPU) A buffer's device address as taken when it was made (no driver call a buffer a frame), or asked now.
VkDeviceAddress address_of(VkDevice device, const DeviceBuffer& buffer)
{
    return buffer.address != 0 ? buffer.address : address_of(device, buffer.buffer);
}

VkDeviceAddress align_up(VkDeviceAddress value, VkDeviceSize alignment)
{
    return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
}

// An acceleration structure and the buffer it is in.
struct Structure {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    DeviceBuffer memory;
    VkDeviceAddress address = 0; // the structure's (vkGetAccelerationStructureDeviceAddressKHR)
};

// A mesh registered (add_mesh): what it is built from and its BLAS.
struct Mesh {
    rt::Geometry geometry;
    Structure blas;
    DeviceBuffer list_indices; // a strip's (or an unindexed strip's) triangles as a list, 32-bit
    uint32_t triangles = 0;
    uint32_t max_vertex = 0;
    bool refused = false; // not buildable (logged)
    bool built = false;
    bool needs_build = true;
    bool needs_refit = false;
    uint32_t refits = 0; // since the last build
    uint32_t query = 0;  // its compacted-size query (when query_serial != kNoQuery)
    uint64_t query_serial = kNoQuery; // the submission that wrote it
    bool compacted = false;
    bool compaction_wanted = false; // built to be compacted, its size not asked for yet (every query was in use)
    VkDeviceSize built_bytes = 0; // the BLAS's size as built (before compaction)
    // (round OM - vulkan_rt_micromaps.h) its opacity micromap, the one its next build bakes (mode kNone: none asked),
    // the key that couldn't be made (not asked again), the vertex buffer's writes its alphas were hashed at and the
    // frame's round that last looked at it
    MeshMicromap micromap;
    MicromapKey wanted;
    MicromapKey micromap_refused;
    uint64_t wanted_writes = 0;
    uint64_t micromap_round = 0;
    // (round PERF2) the vertices' alpha hash last taken (plan_micromaps), at their writes and count: a mesh whose key was
    // refused asked for it again every frame - its vertices hashed again each time though nothing was written
    uint64_t hashed_alpha = 0;
    uint64_t hashed_writes = 0;
    uint32_t hashed_vertices = 0;
    bool hashed = false;
};

// A frame in flight's TLAS and the instances it is built from.
struct FrameScene {
    Structure tlas;
    uint32_t capacity = 0; // instances it was made for
    DeviceBuffer instances; // processor-written, kInstanceAlignment-aligned at instances_address
    VkDeviceAddress instances_address = 0;
    uint64_t frame = 0;
    uint32_t count = 0;
    std::vector<rt::MeshId> meshes; // per instance (the probe's)
    bool built = false;
    // (R5's reflections) a GeometryRecord per instance (processor-written, made with the instances' buffer) and how
    // many instances have a reflective material
    DeviceBuffer geometry;
    uint32_t reflective = 0;
    // (round NOBIAS3 - SceneView::live_key / light_key) which instances are live, and which of those read a light stream
    uint64_t live_key = 0;
    uint64_t light_key = 0;
    // (the objects' shadows) the record's objects' lights (rt::ObjectLight, kObjectLightFloats floats each - at most an
    // instance's worth), read by address from their instances' rows
    DeviceBuffer object_lights;
    // (round WAVES) the record's water surfaces (rt::WaterSurface, kWaterSurfaceFloats floats each), likewise
    DeviceBuffer water_surfaces;
    // (round PERSIST - the persistent instance data, written where it changed: write_changed) what the slot's instances
    // and geometry rows hold, as last written - cleared when its buffers are made again
    std::vector<VkAccelerationStructureInstanceKHR> written_instances;
    std::vector<GeometryRecord> written_rows;
};

// (round PERSIST) The buffers a geometry row names by address - its vertices, indices and light stream (null: none) - and
// the version of each it took (Buffer::current then): held again for each frame that reads the row.
struct RowSources {
    std::array<Buffer*, 4> buffers{}; // (round RAMP1: and its normals' stream)
    std::array<std::size_t, 4> versions{};
};

// The probe's compute pass (made on first use).
struct ProbePass {
    bool tried = false;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
};

// What the probe shader reads and writes (std430).
struct PackedRay {
    std::array<float, 4> origin_t_min{};
    std::array<float, 4> direction_t_max{};
    std::array<uint32_t, 4> cull_mask{}; // (x)
};
struct PackedHit {
    float t = 0.0F;
    uint32_t instance = 0;
    uint32_t custom_index = 0;
    uint32_t primitive = 0;
    std::array<float, 2> barycentrics{};
    uint32_t flags = 0; // 1: hit, 2: front face
    float seen_through = 1.0F; // (round PT-B: rt::ProbeResult::seen_through)
    std::array<float, 4> albedo{1.0F, 1.0F, 1.0F, 0.0F}; // (round BAKEALB: rt::ProbeResult::albedo - rgb)
};
constexpr uint32_t kProbeHitFlag = 1;
constexpr uint32_t kProbeFrontFlag = 2;

// (the shader's head: the TLAS, the material table at set 1 and the geometry table at binding 3 - for the cut-outs - go
// before it: probe_source)
constexpr const char* kProbeShader = R"(
layout(local_size_x = 64) in;
// (cull_mask.y: 1 - the cut-outs by alpha, 2 - the hit's albedo wanted)
struct Ray { vec4 origin_t_min; vec4 direction_t_max; uvec4 cull_mask; };
struct Hit { float t; uint instance; uint custom_index; uint primitive; vec2 barycentrics; uint flags; uint pad;
             vec4 albedo; };
const uint PROBE_OBJECT_FLAG = 32u; // (rt::kObject)
const uint PROBE_APART_FLAG = 512u; // (round PG: rt::kDrawnApart)
layout(std430, set = 0, binding = 1) readonly buffer Rays { Ray rays[]; };
layout(std430, set = 0, binding = 2) writeonly buffer Hits { Hit hits[]; };
layout(push_constant) uniform Count { uint count; } given;
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= given.count) {
        return;
    }
    Ray ray = rays[i];
    bool cutouts = (ray.cull_mask.y & 1u) != 0u;
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, cutouts ? gl_RayFlagsNoneEXT : gl_RayFlagsOpaqueEXT, ray.cull_mask.x & 0xFFu,
                          ray.origin_t_min.xyz, ray.origin_t_min.w, ray.direction_t_max.xyz, ray.direction_t_max.w);
    while (rayQueryProceedEXT(query)) {
        // (the cut-outs: the one lighting path's test - vulkan_rt_scene.h cutout_rays_glsl -; an object's never - but
        // (round PG) one drawn apart by it, as every light ray takes it: kMaskDrawnApart, which the bake never asks for)
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint instance = rayQueryGetIntersectionInstanceIdEXT(query, false);
            uint kinds = geometry_record(instance).instance_flags;
            if (((kinds & PROBE_OBJECT_FLAG) == 0u || (kinds & PROBE_APART_FLAG) != 0u) &&
                cutout_kept(instance, rayQueryGetIntersectionPrimitiveIndexEXT(query, false),
                            rayQueryGetIntersectionInstanceCustomIndexEXT(query, false),
                            rayQueryGetIntersectionBarycentricsEXT(query, false))) {
                rayQueryConfirmIntersectionEXT(query);
            }
        }
    }
    Hit hit;
    hit.t = 0.0;
    hit.instance = 0;
    hit.custom_index = 0;
    hit.primitive = 0;
    hit.barycentrics = vec2(0.0);
    hit.flags = 0;
    hit.pad = 0;
    hit.albedo = vec4(1.0, 1.0, 1.0, 0.0);
    if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
        hit.t = rayQueryGetIntersectionTEXT(query, true);
        hit.instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
        hit.custom_index = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
        hit.primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
        hit.barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, true);
        hit.flags = 1u | (rayQueryGetIntersectionFrontFaceEXT(query, true) ? 2u : 0u);
        // (round BAKEALB) the hit's albedo - the renderers' definition (hit_albedo), what the hit reflects
        if ((ray.cull_mask.y & 2u) != 0u) {
            hit.albedo = vec4(hit_albedo(hit.instance, hit.primitive, hit.custom_index, hit.barycentrics), 0.0);
        }
    }
    // (round PT-B) with the cut-outs - the one lighting path's test - the light the seen-through surfaces before the hit
    // (or the ray's end) let through: ray_light's share (the mean of its three channels)
    float through = 1.0;
    if (cutouts) {
        float reach = (hit.flags & 1u) != 0u ? hit.t : ray.direction_t_max.w;
        vec3 seen = seen_through(ray.cull_mask.x & 0xFFu, ray.origin_t_min.xyz, ray.direction_t_max.xyz, reach);
        through = (seen.r + seen.g + seen.b) * (1.0 / 3.0);
    }
    hit.pad = floatBitsToUint(through);
    hits[i] = hit;
}
)";

// The scene: one, while the device has ray tracing.
class VulkanRayTracing final : public rt::RayTracing {
public:
    [[nodiscard]] bool available() const override { return true; }
    void add_mesh(rt::MeshId mesh, const rt::Geometry& geometry) override;
    void remove_mesh(rt::MeshId mesh) override;
    void mesh_changed(rt::MeshId mesh) override;
    // (the material table: vulkan_rt_materials.h - any thread)
    void set_material(rt::MaterialId material, const rt::Material& surface) override;
    void remove_material(rt::MaterialId material) override;
    [[nodiscard]] rt::TexelAlpha texture_alpha(GpuTexture* texture) const override; // (round PT-B)
    [[nodiscard]] std::array<float, 4> texture_mean(GpuTexture* texture) const override;
    void update_mesh(rt::MeshId mesh, const rt::Geometry& geometry) override;
    void begin_frame(const rt::FrameRecord& record) override;
    void new_world() override;
    void prepare_frame() override;
    rt::ProbeResult probe(const rt::ProbeRequest& ray) override;
    std::string describe_light(const std::array<float, 3>& point) override;
    void probe_many(std::span<const rt::ProbeRequest> rays, std::vector<rt::ProbeResult>* results) override;
    uint64_t probe_later(std::span<const rt::ProbeRequest> rays) override;
    bool probe_ready(uint64_t ticket, std::vector<rt::ProbeResult>* results) override;
    void probe_forget(uint64_t ticket) override;
    void set_light_stream(rt::MeshId mesh, GpuVertexBuffer* stream) override;
    void set_emission_map(rt::MeshId mesh, GpuTexture* map) override; // (round SUBPIX)
};

// (added for the relit mode's moving light) Rays recorded into a frame's work (probe_later), answered once the device
// has done it: their hits' read-back buffer, the submission they went with and the instances' meshes then.
struct LaterProbe {
    uint64_t ticket = 0;
    uint64_t serial = 0;
    DeviceBuffer hits;
    std::size_t count = 0;
    std::vector<rt::MeshId> meshes;
};

struct Scene {
    bool installed = false;
    uint64_t history_cut = 0; // (round S2) the lighting's cut the temporal histories were last started again for
    VkDevice device = nullptr;
    VkDeviceSize scratch_alignment = 1;
    std::string device_name;
    std::unordered_map<rt::MeshId, Mesh> meshes;
    std::unordered_map<rt::MaterialId, float> alpha_refs; // each material's alpha reference (0..1), from set_material
    std::unordered_set<rt::MaterialId> reflective;        // (R5's reflections) the materials with a reflectivity
    std::unordered_map<rt::MeshId, GpuVertexBuffer*> light_streams; // (the light energy audit) set_light_stream's
    std::unordered_map<rt::MeshId, GpuTexture*> emission_maps;      // (round SUBPIX) set_emission_map's
    std::vector<VkAccelerationStructureInstanceKHR> instance_scratch; // (round PG: write_instances' - reused)
    std::vector<GeometryRecord> row_scratch;
    // (round CPU) write_instances' rows a mesh - the map's entries kept from frame to frame, those unused for a while
    // dropped.
    // (round PERSIST - the persistent GPU scene: UE's GPU Scene / Frostbite's persistent TLAS instance data, kept and
    // updated where it changed) A row is made again only when what it was made from changed: its Mesh (registered again,
    // its geometry replaced or removed: `stale`), whether it is built, its triangles and strip list, the version of each
    // buffer it names (a dynamic buffer's discard moves to another), and the scene's row inputs (rows_generation: a
    // buffer released or made, a light stream or emission map given, the material table's slots). A kept row's buffer
    // versions are held again each frame - the rest is as made. (round PACE: the frame's pre-exposure is no longer a
    // row's - the table's frame constants, GeometryFrame -, so a relit mesh's row is as static as any other)
    struct MeshRow {
        uint64_t used = 0; // the write_instances call it was last used in
        bool stale = true;
        uint64_t generation = 0; // rows_generation when it was made
        const Mesh* mesh = nullptr;
        bool built = false;
        uint32_t triangles = 0;
        VkBuffer list = VK_NULL_HANDLE;
        RowSources sources; // the buffers it names and their versions then
        GeometryRecord row;
    };
    std::unordered_map<rt::MeshId, MeshRow> mesh_rows;
    uint64_t rows_made = 0; // write_instances' calls
    uint64_t rows_generation = 1;
    uint64_t slots_seen = 0; // (the material table's slot changes rows_generation last took in)
    // (round PERSIST) each place of the record's instances as the last frame had it: its mesh's row (found again without a
    // lookup while the world is recorded in the same order) and its material's facts (made.reflective, alpha_tested_for)
    // as they were at materials_generation - set_material / remove_material move it on
    struct Place {
        rt::MeshId mesh = 0;
        MeshRow* row = nullptr;
        uint64_t material = 0;
        uint32_t flags = 0;
        uint64_t generation = 0;
        bool reflective = false;
        bool tested = false;
    };
    std::vector<Place> places;
    uint64_t materials_generation = 1;
    SceneRowsMode rows_mode = SceneRowsMode::kOn;
    std::array<FrameScene, Frames::kSlots> frames{};
    uint32_t current = 0; // the slot of the last TLAS built
    bool any_built = false;
    DeviceBuffer scratch;
    VkDeviceAddress scratch_address = 0; // aligned
    VkDeviceSize scratch_bytes = 0;      // usable from scratch_address
    VkQueryPool queries = VK_NULL_HANDLE;
    std::vector<uint32_t> free_queries;
    ProbePass probe;
    SceneStats stats;
    double last_log = 0.0;
    double last_counted = 0.0; // (round PACE) when count_bytes last walked the meshes for the frame's build
    bool budget_logged = false;
    bool changed = false; // built or compacted since the scene's last line
    uint32_t compactions_wanted = 0; // meshes with compaction_wanted
    std::vector<LaterProbe> later; // (probe_later's, not answered yet - one at a time: the probe's descriptor set)
    uint64_t next_ticket = 1;
    // (round OM) the micromaps' inputs as last looked at (vulkan_backend.h baked_input_writes, MaterialTable::changes)
    // and each frame's round
    uint64_t micromap_writes = ~0ULL;
    uint64_t micromap_changes = ~0ULL;
    uint64_t micromap_round = 0;
    std::vector<rt::MeshId> micromap_verdicts; // (meshes whose micromap's verdict isn't in yet)
    VulkanRayTracing backend;
};

Scene& scene()
{
    static core::NoDestroy<Scene> made;
    return made.get();
}

double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags writes, VkPipelineStageFlags to,
             VkAccessFlags reads)
{
    const VkMemoryBarrier memory{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = writes, .dstAccessMask = reads};
    vkCmdPipelineBarrier(commands, from, to, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

constexpr VkPipelineStageFlags kBuildStage = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
constexpr VkAccessFlags kStructureAccess =
    VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
// What reads a TLAS after it is built (ray queries), and what may write the build's inputs after (the next uploads).
constexpr VkPipelineStageFlags kAfterBuild = kBuildStage | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;

// Something released while the device may still use it: destroyed once the frame being recorded is over (round GF -
// vulkan_frames.h: a frame's TLAS names its BLASes, its geometry table the buffers, for every pass of the frame - also
// after a read-back has finished it part-way, which once let them be destroyed under the frame's later passes); at once
// when nothing is drawn (the device idle).
void retire(Backend& state, VkAccelerationStructureKHR handle, DeviceBuffer* memory)
{
    if (handle == VK_NULL_HANDLE && memory->buffer == VK_NULL_HANDLE) {
        return;
    }
    if (state.draws_made) {
        state.frames.retire(handle, *memory);
    } else {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyAccelerationStructureKHR(state.context.device(), handle, nullptr);
        }
        state.memory.destroy_buffer(memory);
    }
    *memory = DeviceBuffer{};
}

void retire_structure(Backend& state, Structure* structure)
{
    retire(state, structure->handle, &structure->memory);
    *structure = Structure{};
}

// A structure of `bytes` in a buffer of its own.
bool make_structure(Backend& state, VkAccelerationStructureTypeKHR type, VkDeviceSize bytes, Structure* made)
{
    *made = Structure{};
    if (!state.memory.create_buffer(bytes,
                                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kDevice, &made->memory)) {
        return false;
    }
    state.memory.name_buffer(made->memory, type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                                               ? "a frame's TLAS"
                                               : "a mesh's BLAS"); // (round GF: the crash report's)
    const VkAccelerationStructureCreateInfoKHR info{.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                                                    .pNext = nullptr,
                                                    .createFlags = 0,
                                                    .buffer = made->memory.buffer,
                                                    .offset = 0,
                                                    .size = bytes,
                                                    .type = type,
                                                    .deviceAddress = 0};
    if (vkCreateAccelerationStructureKHR(state.context.device(), &info, nullptr, &made->handle) != VK_SUCCESS) {
        state.memory.destroy_buffer(&made->memory);
        *made = Structure{};
        return false;
    }
    const VkAccelerationStructureDeviceAddressInfoKHR address{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .pNext = nullptr,
        .accelerationStructure = made->handle};
    made->address = vkGetAccelerationStructureDeviceAddressKHR(state.context.device(), &address);
    return true;
}

// The scratch buffer at least `bytes` (from its aligned address), made again larger when it isn't.
bool ensure_scratch(Backend& state, Scene& made, VkDeviceSize bytes)
{
    if (made.scratch_bytes >= bytes && made.scratch.buffer != VK_NULL_HANDLE) {
        return true;
    }
    retire(state, VK_NULL_HANDLE, &made.scratch);
    const VkDeviceSize wanted = std::max(bytes, made.scratch_bytes * 2);
    if (!state.memory.create_buffer(wanted + made.scratch_alignment,
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kDevice, &made.scratch)) {
        made.scratch_bytes = 0;
        made.scratch_address = 0;
        return false;
    }
    state.memory.name_buffer(made.scratch, "the scene's build scratch"); // (round GF)
    const VkDeviceAddress start = address_of(made.device, made.scratch);
    made.scratch_address = align_up(start, made.scratch_alignment);
    made.scratch_bytes = wanted + made.scratch_alignment - (made.scratch_address - start);
    return true;
}

// --- meshes ------------------------------------------------------------------------------------------------------

// The buffer behind a handle, if the Gpu still has it.
Buffer* live_buffer(Backend& state, Buffer* buffer)
{
    return buffer != nullptr && state.buffers.contains(buffer) && !buffer->versions.empty() ? buffer : nullptr;
}

BufferVersion& current_version(Buffer* buffer) { return core::at(buffer->versions, buffer->current); }

// A buffer's bytes as the processor last wrote them: a static one's copy, a dynamic one's current memory.
std::span<const uint8_t> written_bytes(Buffer* buffer)
{
    if (!buffer->dynamic) {
        return buffer->shadow;
    }
    const DeviceBuffer& memory = current_version(buffer).memory;
    if (memory.mapped == nullptr) {
        return {};
    }
    return {static_cast<const uint8_t*>(memory.mapped), static_cast<std::size_t>(memory.bytes)};
}

// `count` indices from index `first` of an index buffer, as 32-bit values; false when they aren't all there.
bool read_indices(Buffer* buffer, uint32_t first, uint32_t count, bool wide, std::vector<uint32_t>* out)
{
    const std::span<const uint8_t> bytes = written_bytes(buffer);
    const std::size_t size = wide ? kIndex32Bytes : kIndex16Bytes;
    const std::size_t from = static_cast<std::size_t>(first) * size;
    if (from + (static_cast<std::size_t>(count) * size) > bytes.size()) {
        return false;
    }
    out->resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        const std::span<const uint8_t> one = bytes.subspan(from + (i * size), size);
        if (wide) {
            uint32_t value = 0;
            std::memcpy(&value, one.data(), sizeof(value));
            core::at(*out, i) = value;
        } else {
            uint16_t value = 0;
            std::memcpy(&value, one.data(), sizeof(value));
            core::at(*out, i) = value;
        }
    }
    return true;
}

// Index `at` of the renderer's copy of a mesh's indices (Geometry::cpu_indices: from index_offset).
uint32_t index_at(const rt::Geometry& geometry, uint32_t at)
{
    const std::size_t size = geometry.indices_32bit ? kIndex32Bytes : kIndex16Bytes;
    const std::span<const uint8_t> bytes(static_cast<const uint8_t*>(geometry.cpu_indices),
                                         static_cast<std::size_t>(geometry.index_count) * size);
    if (geometry.indices_32bit) {
        uint32_t value = 0;
        std::memcpy(&value, bytes.subspan(at * size, size).data(), sizeof(value));
        return value;
    }
    uint16_t value = 0;
    std::memcpy(&value, bytes.subspan(at * size, size).data(), sizeof(value));
    return value;
}

// Why a mesh can't be built ("" when it can), its triangles counted and its largest vertex index found, a strip's
// triangles listed (32-bit, into `list`: strip triangle i is list triangle i, its odd ones turned back round).
std::string plan_mesh(Backend& state, Mesh* mesh, std::vector<uint32_t>* list, std::vector<uint32_t>* all_corners)
{
    const rt::Geometry& geometry = mesh->geometry;
    const Buffer* const vertices = live_buffer(state, object(geometry.vertices));
    if (vertices == nullptr || vertices->index) {
        return "no vertex buffer";
    }
    if (geometry.vertex_stride % kFloatBytes != 0 || geometry.position_offset % kFloatBytes != 0 ||
        geometry.vertex_offset % kFloatBytes != 0 || geometry.vertex_stride < kPositionBytes) {
        return "positions not 4-byte aligned";
    }
    std::vector<uint32_t> source;
    const bool indexed = geometry.indices != nullptr;
    if (indexed) {
        Buffer* const indices = live_buffer(state, object(geometry.indices));
        if (indices == nullptr || !indices->index) {
            return "no index buffer";
        }
        if (geometry.cpu_indices != nullptr) { // (the renderer's own copy, from index_offset)
            source.resize(geometry.index_count);
            for (uint32_t i = 0; i < geometry.index_count; ++i) {
                core::at(source, i) = index_at(geometry, i);
            }
        } else if (!read_indices(indices, geometry.index_offset, geometry.index_count, geometry.indices_32bit,
                                 &source)) {
            return "indices past the buffer's end";
        }
    }
    const uint32_t corners = indexed ? geometry.index_count : geometry.vertex_count;
    if (geometry.strip) {
        mesh->triangles = corners > kStripCorners ? corners - kStripCorners : 0;
    } else {
        mesh->triangles = corners / kListCorners;
    }
    if (mesh->triangles == 0) {
        return "no triangles";
    }
    uint32_t largest = 0;
    if (indexed) {
        largest = *std::ranges::max_element(source);
    } else {
        largest = geometry.vertex_count - 1;
    }
    mesh->max_vertex = largest;
    const uint64_t end = geometry.vertex_offset + (static_cast<uint64_t>(largest) * geometry.vertex_stride) +
                         geometry.position_offset + kPositionBytes;
    if (end > vertices->bytes) {
        return "vertices past the buffer's end";
    }
    list->clear();
    if (all_corners != nullptr && !geometry.strip) { // (round OM: a list's corners as they are - its micromap's level)
        if (indexed) {
            *all_corners = std::move(source);
        } else {
            all_corners->resize(std::size_t{mesh->triangles} * kListCorners);
            for (std::size_t i = 0; i < all_corners->size(); ++i) {
                core::at(*all_corners, i) = static_cast<uint32_t>(i);
            }
        }
    }
    if (geometry.strip) {
        list->reserve(static_cast<std::size_t>(mesh->triangles) * kListCorners);
        const auto corner = [&](uint32_t at) { return indexed ? core::at(source, at) : at; };
        for (uint32_t i = 0; i < mesh->triangles; ++i) {
            const bool odd = (i & 1U) != 0;
            list->push_back(corner(odd ? i + 1 : i));
            list->push_back(corner(odd ? i : i + 1));
            list->push_back(corner(i + 2));
        }
        if (all_corners != nullptr) {
            *all_corners = *list;
        }
    }
    return {};
}

// The triangles' description for a build (the buffers' addresses now: a dynamic buffer's current memory).
VkAccelerationStructureGeometryKHR triangles_of(Backend& state, const Mesh& mesh)
{
    const rt::Geometry& geometry = mesh.geometry;
    Buffer* const vertices = object(geometry.vertices);
    BufferVersion& vertex_version = current_version(vertices);
    vertex_version.last_use = state.frames.serial(); // (a later copy into it waits for the build: vulkan_gpu.cpp)
    const VkDevice device = state.context.device();
    const VkDeviceAddress vertex_address =
        address_of(device, vertex_version.memory) + geometry.vertex_offset + geometry.position_offset;
    VkIndexType index_type = VK_INDEX_TYPE_NONE_KHR;
    VkDeviceAddress index_address = 0;
    if (mesh.list_indices.buffer != VK_NULL_HANDLE) {
        index_type = VK_INDEX_TYPE_UINT32;
        index_address = address_of(device, mesh.list_indices);
    } else if (geometry.indices != nullptr) {
        Buffer* const indices = object(geometry.indices);
        BufferVersion& index_version = current_version(indices);
        index_version.last_use = state.frames.serial();
        index_type = geometry.indices_32bit ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
        index_address = address_of(device, index_version.memory) +
                        (static_cast<VkDeviceAddress>(geometry.index_offset) *
                         (geometry.indices_32bit ? kIndex32Bytes : kIndex16Bytes));
    }
    VkAccelerationStructureGeometryKHR made{};
    made.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    made.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    // (opaque or not: the instance says - vulkan_rt_scene.h; path tracing, stage 3: a triangle a candidate once a ray -
    // the light through blended surfaces is a product over them, which a triangle met twice would count twice)
    made.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
    made.geometry.triangles = VkAccelerationStructureGeometryTrianglesDataKHR{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
        .pNext = nullptr,
        .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
        .vertexData = {.deviceAddress = vertex_address},
        .vertexStride = geometry.vertex_stride,
        .maxVertex = mesh.max_vertex,
        .indexType = index_type,
        .indexData = {.deviceAddress = index_address},
        .transformData = {.deviceAddress = 0}};
    return made;
}

VkBuildAccelerationStructureFlagsKHR blas_flags(const Mesh& mesh)
{
    if (mesh.geometry.dynamic && mesh.geometry.rebuilt) {
        return VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR; // (round PG: built anew at each change)
    }
    return mesh.geometry.dynamic ? (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR |
                                    VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR)
                                 : (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                                    VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
}

void release_query(Scene& made, Mesh* mesh)
{
    if (mesh->query_serial != kNoQuery) {
        made.free_queries.push_back(mesh->query);
        mesh->query_serial = kNoQuery;
    }
}

void forget_mesh(Backend& state, Scene& made, Mesh* mesh)
{
    if (mesh->compaction_wanted) {
        mesh->compaction_wanted = false;
        --made.compactions_wanted;
    }
    release_query(made, mesh);
    retire_structure(state, &mesh->blas);
    retire(state, VK_NULL_HANDLE, &mesh->list_indices);
    micromap_retire(state, &mesh->micromap); // (round OM)
    mesh->wanted = MicromapKey{};
}

// One build or update recorded in a batch.
struct BuildJob {
    Mesh* mesh = nullptr;
    rt::MeshId id = 0; // (round OM)
    VkAccelerationStructureGeometryKHR geometry{};
    MicromapAttach attach; // (round OM) the mesh's micromap, when `attached`
    bool attached = false;
    VkAccelerationStructureBuildGeometryInfoKHR info{};
    VkAccelerationStructureBuildRangeInfoKHR range{};
    VkDeviceSize scratch = 0;
    bool compact = false;
};

// The jobs recorded in batches whose scratch fits the scratch buffer (each its own aligned part), a barrier between
// batches (the scratch is shared) - after the barrier before the first.
void record_builds(Scene& made, VkCommandBuffer commands, std::vector<BuildJob>& jobs)
{
    std::size_t start = 0;
    while (start < jobs.size()) {
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> ranges;
        VkDeviceSize offset = 0;
        std::size_t end = start;
        while (end < jobs.size()) {
            BuildJob& job = core::at(jobs, end);
            const VkDeviceSize needed = align_up(job.scratch, made.scratch_alignment);
            if (end > start && offset + needed > made.scratch_bytes) {
                break;
            }
            job.info.pGeometries = &job.geometry;
            if (job.attached) { // (round OM: the copy's own pointers)
                job.attach.triangles.pUsageCounts = &job.attach.usage;
                job.geometry.geometry.triangles.pNext = &job.attach.triangles;
            }
            job.info.scratchData = {.deviceAddress = made.scratch_address + offset};
            infos.push_back(job.info);
            ranges.push_back(&job.range);
            offset += needed;
            ++end;
        }
        if (start > 0) {
            barrier(commands, kBuildStage, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, kBuildStage,
                    kStructureAccess);
        }
        vkCmdBuildAccelerationStructuresKHR(commands, static_cast<uint32_t>(infos.size()), infos.data(),
                                            ranges.data());
        start = end;
    }
}

// --- the scene's line, the reasons ----------------------------------------------------------------------------------

void log_scene(Scene& made, bool now)
{
    const double time = seconds_now();
    if (!now && time - made.last_log < kLogSeconds) {
        return;
    }
    made.last_log = time;
    const SceneStats& stats = made.stats;
    get_log("vulkan: ray tracing scene: %u meshes (%u built, %u compacted, %u dynamic, %u refused), BLAS %.1f MB "
            "(%.1f MB before compaction), TLAS + instances %.1f MB, scratch %.1f MB; %u instances in the last TLAS; "
            "%llu builds, %llu refits, %llu TLAS builds (asked for: %llu new meshes, %llu new geometry, %llu written; %llu "
            "dynamic ones after their refits); buffers released before their users: %llu meshes, %llu light streams; "
            "geometry rows made %llu, kept %llu (their inputs changed %llu times; checked %llu, %llu differing); "
            "written %.1f %% of the instances' bytes, %.1f %% of the rows'",
            stats.meshes, stats.built, stats.compacted, stats.dynamic, stats.refused,
            static_cast<double>(stats.blas_bytes) / kMegabyte, static_cast<double>(stats.built_bytes) / kMegabyte,
            static_cast<double>(stats.tlas_bytes) / kMegabyte, static_cast<double>(stats.scratch_bytes) / kMegabyte,
            stats.last_instances, static_cast<unsigned long long>(stats.builds),
            static_cast<unsigned long long>(stats.refits), static_cast<unsigned long long>(stats.tlas_builds),
            static_cast<unsigned long long>(stats.asked_new), static_cast<unsigned long long>(stats.asked_geometry),
            static_cast<unsigned long long>(stats.asked_written),
            static_cast<unsigned long long>(stats.rebuilt_after_refits),
            static_cast<unsigned long long>(stats.released_first_meshes),
            static_cast<unsigned long long>(stats.released_first_streams),
            static_cast<unsigned long long>(stats.rows_made), static_cast<unsigned long long>(stats.rows_kept),
            static_cast<unsigned long long>(stats.rows_generations),
            static_cast<unsigned long long>(stats.rows_checked), static_cast<unsigned long long>(stats.rows_differing),
            stats.instance_bytes > 0 ? 100.0 * static_cast<double>(stats.instance_bytes_written) /
                                           static_cast<double>(stats.instance_bytes)
                                     : 0.0,
            stats.rows_bytes > 0 ? 100.0 * static_cast<double>(stats.rows_bytes_written) / static_cast<double>(stats.rows_bytes)
                                 : 0.0);
    if (micromaps_on()) { // (round OM)
        const MicromapStats micro = micromap_stats();
        const auto count = [&micro](MicromapMode mode, uint32_t state) {
            return static_cast<unsigned long long>(
                core::at(micro.states, (static_cast<std::size_t>(mode) * 4) + state));
        };
        get_log("vulkan: ray tracing scene: opacity micromaps on %u meshes, %.1f MB, %llu micro-triangles; %llu bakes, "
                "%llu dropped (deciding under a quarter) "
                "(micro-triangles baked transparent / opaque / unknown: cut-outs %llu / %llu / %llu, seen-through solid "
                "%llu / - / %llu, seen-through blended %llu / - / %llu)",
                micro.meshes, static_cast<double>(micro.bytes) / kMegabyte,
                static_cast<unsigned long long>(micro.micro_triangles), static_cast<unsigned long long>(micro.bakes),
                static_cast<unsigned long long>(micro.dropped), count(MicromapMode::kCutout, 0), count(MicromapMode::kCutout, 1), count(MicromapMode::kCutout, 3),
                count(MicromapMode::kSeenSolid, 0), count(MicromapMode::kSeenSolid, 2),
                count(MicromapMode::kSeenBlended, 0), count(MicromapMode::kSeenBlended, 2));
    }
}

void count_bytes(Scene& made)
{
    SceneStats& stats = made.stats;
    stats.meshes = static_cast<uint32_t>(made.meshes.size());
    stats.built = 0;
    stats.compacted = 0;
    stats.dynamic = 0;
    stats.refused = 0;
    stats.blas_bytes = 0;
    stats.built_bytes = 0;
    for (const auto& [id, mesh] : made.meshes) {
        stats.built += mesh.built ? 1 : 0;
        stats.compacted += mesh.compacted ? 1 : 0;
        stats.dynamic += mesh.geometry.dynamic ? 1 : 0;
        stats.refused += mesh.refused ? 1 : 0;
        stats.blas_bytes += mesh.blas.memory.bytes;
        stats.built_bytes += mesh.compacted ? mesh.built_bytes : mesh.blas.memory.bytes;
    }
    stats.tlas_bytes = 0;
    for (const FrameScene& frame : made.frames) {
        stats.tlas_bytes += frame.tlas.memory.bytes + frame.instances.bytes;
    }
    stats.scratch_bytes = made.scratch.bytes;
    stats.retired_pending = static_cast<uint32_t>(backend().frames.retired_count()); // (round GF: the frames hold them)
}

// Why the device has no ray tracing ("" when it has it).
std::string missing_for_ray_tracing(const Backend& state)
{
    if (!state.options.ray_tracing) {
        return "not asked for ([Graphics] ray_tracing=1 turns it on)";
    }
    if (!state.context.draws_supported()) {
        return "the device can't draw (no dynamic rendering or push descriptors)";
    }
    const VkPhysicalDevice physical = state.context.physical_device();
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> offered(count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, offered.data());
    std::string missing;
    for (const char* name : {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
                             VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME}) {
        const bool has = std::ranges::any_of(offered, [name](const VkExtensionProperties& each) {
            return std::string_view(std::data(each.extensionName)) == name;
        });
        if (!has) {
            missing += missing.empty() ? "" : ", ";
            missing += name;
        }
    }
    if (!missing.empty()) {
        return "the device lacks " + missing;
    }
    return "the device lacks a feature it needs (buffer device addresses, descriptor indexing, scalar layout, "
           "acceleration structures or ray queries)";
}

// --- the probe's pass -----------------------------------------------------------------------------------------------

// The probe's shader: the TLAS (u_scene), the material table (set 1) and the frame's geometry table (binding 3) - the
// one lighting path's cut-out test with them -, then its body.
std::string probe_source()
{
    std::string source = "#version 460\n#extension GL_EXT_ray_query : require\n";
    source += "layout(set = 0, binding = 0) uniform accelerationStructureEXT u_scene;\n";
    source += "#define THUG2_MATERIAL_SET 1\n";
    source += material_glsl();
    source += "#define THUG2_GEOMETRY_SET 0\n#define THUG2_GEOMETRY_BINDING 3\n";
    source += scene_geometry_glsl();
    source += cutout_rays_glsl();
    source += rt::kDisplayTransferGlsl;
    source += hit_albedo_glsl(); // (round BAKEALB: the hit's albedo - the relit bounce's rays)
    source += kProbeShader;
    return source;
}

bool make_probe_pass(Scene& made, const Backend& state)
{
    ProbePass& pass = made.probe;
    if (pass.tried) {
        return pass.pipeline != VK_NULL_HANDLE;
    }
    pass.tried = true;
    if (!state.materials.ready()) {
        get_log("vulkan: the ray probe has no material table (its cut-outs' test)");
        return false;
    }
    const CompiledShader compiled = compile_rt_glsl(RtShaderStage::kCompute, probe_source());
    if (!compiled.ok) {
        get_log("vulkan: the ray probe's shader doesn't compile: %s", compiled.log.c_str());
        return false;
    }
    const std::array<VkDescriptorSetLayoutBinding, 4> bindings{{
        {.binding = 0,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
         .pImmutableSamplers = nullptr},
        {.binding = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
         .pImmutableSamplers = nullptr},
        {.binding = 2,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
         .pImmutableSamplers = nullptr},
        {.binding = 3, // (the frame's geometry table: the cut-outs' texture coordinates)
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
         .pImmutableSamplers = nullptr},
    }};
    const VkDescriptorSetLayoutCreateInfo layout{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                 .pNext = nullptr,
                                                 .flags = 0,
                                                 .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                 .pBindings = bindings.data()};
    const VkPushConstantRange push{.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = sizeof(uint32_t)};
    if (vkCreateDescriptorSetLayout(made.device, &layout, nullptr, &pass.layout) != VK_SUCCESS) {
        return false;
    }
    const std::array<VkDescriptorSetLayout, 2> set_layouts{pass.layout, state.materials.layout()};
    const VkPipelineLayoutCreateInfo pipeline_layout{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .setLayoutCount = static_cast<uint32_t>(set_layouts.size()),
                                                     .pSetLayouts = set_layouts.data(),
                                                     .pushConstantRangeCount = 1,
                                                     .pPushConstantRanges = &push};
    if (vkCreatePipelineLayout(made.device, &pipeline_layout, nullptr, &pass.pipeline_layout) != VK_SUCCESS) {
        return false;
    }
    const VkShaderModuleCreateInfo module_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                               .pNext = nullptr,
                                               .flags = 0,
                                               .codeSize = compiled.spirv.size() * sizeof(uint32_t),
                                               .pCode = compiled.spirv.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(made.device, &module_info, nullptr, &module) != VK_SUCCESS) {
        return false;
    }
    const VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .pNext = nullptr,
                                           .flags = 0,
                                           .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                     .module = module,
                                                     .pName = "main",
                                                     .pSpecializationInfo = nullptr},
                                           .layout = pass.pipeline_layout,
                                           .basePipelineHandle = VK_NULL_HANDLE,
                                           .basePipelineIndex = -1};
    const VkResult result = vkCreateComputePipelines(made.device, VK_NULL_HANDLE, 1, &info, nullptr, &pass.pipeline);
    vkDestroyShaderModule(made.device, module, nullptr);
    if (result != VK_SUCCESS) {
        pass.pipeline = VK_NULL_HANDLE;
        return false;
    }
    const std::array<VkDescriptorPoolSize, 2> sizes{{
        {.type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1},
        {.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 3},
    }};
    const VkDescriptorPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                          .pNext = nullptr,
                                          .flags = 0,
                                          .maxSets = 1,
                                          .poolSizeCount = static_cast<uint32_t>(sizes.size()),
                                          .pPoolSizes = sizes.data()};
    if (vkCreateDescriptorPool(made.device, &pool, nullptr, &pass.pool) != VK_SUCCESS) {
        return false;
    }
    const VkDescriptorSetAllocateInfo allocate{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                               .pNext = nullptr,
                                               .descriptorPool = pass.pool,
                                               .descriptorSetCount = 1,
                                               .pSetLayouts = &pass.layout};
    return vkAllocateDescriptorSets(made.device, &allocate, &pass.set) == VK_SUCCESS;
}

void destroy_probe_pass(Scene& made)
{
    ProbePass& pass = made.probe;
    if (pass.pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(made.device, pass.pool, nullptr);
    }
    if (pass.pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(made.device, pass.pipeline, nullptr);
    }
    if (pass.pipeline_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(made.device, pass.pipeline_layout, nullptr);
    }
    if (pass.layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(made.device, pass.layout, nullptr);
    }
    pass = ProbePass{};
}

// --- a frame -------------------------------------------------------------------------------------------------------

// Compactions whose sizes are known: a smaller structure made and put in the mesh's place (its address the one the
// TLAS takes from now), the old one handed back for the copy and then retired.
void collect_compactions(Backend& state, Scene& made, std::vector<std::pair<Mesh*, Structure>>* copies)
{
    const uint64_t completed = state.frames.completed();
    for (auto& [id, mesh] : made.meshes) {
        if (mesh.query_serial == kNoQuery || mesh.query_serial > completed) {
            continue;
        }
        VkDeviceSize compact = 0;
        const VkResult result = vkGetQueryPoolResults(made.device, made.queries, mesh.query, 1, sizeof(compact),
                                                      &compact, sizeof(compact), VK_QUERY_RESULT_64_BIT);
        release_query(made, &mesh);
        if (result != VK_SUCCESS || compact == 0 || compact >= mesh.blas.memory.bytes || !mesh.built) {
            mesh.compacted = result == VK_SUCCESS; // (as small as it gets: left as it is)
            continue;
        }
        Structure smaller;
        if (!make_structure(state, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, compact, &smaller)) {
            continue;
        }
        copies->emplace_back(&mesh, mesh.blas);
        mesh.built_bytes = mesh.blas.memory.bytes;
        mesh.blas = smaller;
        mesh.compacted = true;
    }
}

// The frame's TLAS slot made ready for `count` instances (made again larger when it isn't).
bool ensure_frame_scene(Backend& state, Scene& made, FrameScene* frame, uint32_t count)
{
    if (frame->capacity >= count && frame->tlas.handle != VK_NULL_HANDLE) {
        return true;
    }
    const uint32_t capacity = std::max({count, kLeastInstances, frame->capacity * 2});
    retire_structure(state, &frame->tlas);
    retire(state, VK_NULL_HANDLE, &frame->instances);
    retire(state, VK_NULL_HANDLE, &frame->geometry);
    retire(state, VK_NULL_HANDLE, &frame->object_lights);
    retire(state, VK_NULL_HANDLE, &frame->water_surfaces); // (round WAVES)
    frame->capacity = 0;
    frame->written_instances.clear(); // (round PERSIST: the new buffers hold nothing yet)
    frame->written_rows.clear();
    const VkDeviceSize instance_bytes = static_cast<VkDeviceSize>(capacity) * sizeof(VkAccelerationStructureInstanceKHR);
    if (!state.memory.create_buffer(instance_bytes + kInstanceAlignment,
                                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kUpload, &frame->instances) ||
        frame->instances.mapped == nullptr) {
        return false;
    }
    state.memory.name_buffer(frame->instances, "a frame's TLAS instances"); // (round GF: the crash report's)
    // (R5's reflections: the geometry table, a record per instance; round BIND: read by address too - the forward pass's
    // own rays, ff_shaders.cpp)
    // (round PACE: its frame constants first)
    if (!state.memory.create_buffer(kGeometryFrameBytes + (static_cast<VkDeviceSize>(capacity) * sizeof(GeometryRecord)),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kUpload, &frame->geometry) ||
        frame->geometry.mapped == nullptr) {
        return false;
    }
    // (the objects' shadows: the objects' lights, read by address)
    if (!state.memory.create_buffer(static_cast<VkDeviceSize>(capacity) * kObjectLightFloats * sizeof(float),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kUpload, &frame->object_lights) ||
        frame->object_lights.mapped == nullptr) {
        return false;
    }
    state.memory.name_buffer(frame->object_lights, "a frame's objects' lights");
    // (round WAVES: the water bodies' waves, read by address - at most an instance's worth)
    if (!state.memory.create_buffer(static_cast<VkDeviceSize>(capacity) * kWaterSurfaceFloats * sizeof(float),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kUpload, &frame->water_surfaces) ||
        frame->water_surfaces.mapped == nullptr) {
        return false;
    }
    state.memory.name_buffer(frame->water_surfaces, "a frame's water surfaces");
    frame->instances_address = align_up(address_of(made.device, frame->instances), kInstanceAlignment);
    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances = VkAccelerationStructureGeometryInstancesDataKHR{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
        .pNext = nullptr,
        .arrayOfPointers = VK_FALSE,
        .data = {.deviceAddress = frame->instances_address}};
    VkAccelerationStructureBuildGeometryInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1;
    info.pGeometries = &geometry;
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(made.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info,
                                            &capacity, &sizes);
    if (!make_structure(state, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, sizes.accelerationStructureSize,
                        &frame->tlas)) {
        return false;
    }
    frame->capacity = capacity;
    return true;
}

// (round OM: split out of instance_of) An instance's mask and whether it is forced opaque.
struct InstanceShape {
    uint32_t mask = 0;
    bool opaque = false;
};
InstanceShape shape_of(const rt::Instance& given, bool alpha_tested)
{
    // (what R4's shadow rays pick by: vulkan_rt_scene.h)
    uint32_t mask = kMaskWorld;
    // (a transparent instance casts only when it is also alpha tested - render_pc's cut-out blended materials - and its
    // alpha test can reject texels)
    const bool cut_out = (given.flags & rt::kTransparent) != 0 && alpha_tested;
    if ((given.flags & rt::kLightOnly) != 0) {
        mask = kMaskLightOnly; // (round GLAZING: a seal - the light rays' alone)
    } else if ((given.flags & rt::kAddsLight) != 0) {
        mask = kMaskAddsLight; // (round PT-B: light passes it whole - rt_surface_class.h)
    } else if (((given.flags & rt::kTransparent) != 0 && !cut_out) || (given.flags & rt::kCastsShadow) == 0) {
        mask = kMaskNoShadow;
    } else if (alpha_tested) {
        mask = kMaskAlphaTested;
    } else if ((given.flags & rt::kObject) != 0) {
        mask = kMaskObjects;
    }
    // (round PG) drawn apart (particles, billboards): its solid and cut-out kinds a mask of their own - a light
    // ray's and a secondary ray's, never a camera ray's; seen-through and added ones keep theirs
    if ((given.flags & rt::kDrawnApart) != 0 && mask != kMaskAddsLight && mask != kMaskNoShadow) {
        mask = kMaskDrawnApart;
    }
    const bool opaque = (given.flags & rt::kOpaque) != 0 ||
                        ((given.flags & rt::kTransparent) == 0 && (given.flags & rt::kAlphaTested) != 0 && !alpha_tested);
    return {.mask = mask, .opaque = opaque};
}

// An instance as the TLAS takes it; `alpha_tested`: its material's alpha test can reject a texel (alpha_tested_for).
VkAccelerationStructureInstanceKHR instance_of(const rt::Instance& given, const Mesh* mesh, bool alpha_tested)
{
    VkAccelerationStructureInstanceKHR made{};
    for (std::size_t row = 0; row < given.object_to_world.size(); ++row) {
        const std::span<float, 4> into(core::at(made.transform.matrix, row));
        std::ranges::copy(core::at(given.object_to_world, row), into.begin());
    }
    const InstanceShape shape = shape_of(given, alpha_tested);
    const bool live = mesh != nullptr && mesh->built;
    made.instanceCustomIndex = given.material & kCustomIndexMask;
    made.mask = live ? shape.mask : 0;
    // (round REMASTER4: no ray tracing pipeline reads a hit group - every ray is a ray query - so the field carries the
    // instance's mask: a query over several kinds tells a candidate's kind without a ray a kind,
    // rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT - the sky-seen step, vulkan_rt_sky_pass.cpp)
    made.instanceShaderBindingTableRecordOffset = made.mask;
    VkGeometryInstanceFlagsKHR flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    // (round OM - vulkan_rt_micromaps.h) the mesh's opacity micromap: an instance of its material and mode takes its
    // states (neither forced opaque nor forced non-opaque - either would override them); any other instance of the mesh
    // is traced without it, as before
    const bool has_micromap = live && mesh->micromap.handle != VK_NULL_HANDLE;
    const bool uses_micromap = has_micromap && mesh->micromap.key.material == given.material &&
                               mesh->micromap.key.mode == micromap_mode(given, shape.mask, shape.opaque);
    if (!uses_micromap) {
        flags |= shape.opaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
    }
    if (has_micromap && !uses_micromap) {
        flags |= VK_GEOMETRY_INSTANCE_DISABLE_OPACITY_MICROMAPS_EXT;
    }
    made.flags = flags;
    // (0: an inactive instance - a mesh not built, removed or never added - so the instance index stays the record's)
    made.accelerationStructureReference = live ? mesh->blas.address : 0;
    return made;
}

// A strip's triangles as a list in a buffer of the mesh's own (processor-written); false when it can't be made.
bool make_list_indices(Backend& state, Scene& made, Mesh* mesh, const std::vector<uint32_t>& list)
{
    retire(state, VK_NULL_HANDLE, &mesh->list_indices);
    const VkDeviceSize bytes = list.size() * sizeof(uint32_t);
    if (!state.memory.create_buffer(bytes,
                                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kUpload, &mesh->list_indices) ||
        mesh->list_indices.mapped == nullptr) {
        return false;
    }
    state.memory.name_buffer(mesh->list_indices, "a strip mesh's list of corners"); // (round GF)
    std::memcpy(mesh->list_indices.mapped, list.data(), bytes);
    state.memory.flush(mesh->list_indices, 0, bytes);
    return true;
}

// What a mesh needs this frame.
enum class MeshWork : uint8_t { kNone, kBuild, kRefit };

MeshWork work_for(const Mesh& mesh, const std::vector<std::pair<Mesh*, Structure>>& copies)
{
    if (mesh.refused || std::ranges::any_of(copies, [&mesh](const auto& copy) { return copy.first == &mesh; })) {
        return MeshWork::kNone; // (a compaction's copy recorded this frame: a rebuild or refit waits for the next)
    }
    if (mesh.needs_build || (mesh.needs_refit && mesh.refits >= kRefitsBeforeRebuild)) {
        return MeshWork::kBuild;
    }
    return mesh.needs_refit ? MeshWork::kRefit : MeshWork::kNone;
}

// Whether a mesh's buffers are still the Gpu's (else it is forgotten and left out, logged).
bool buffers_live(Backend& state, Scene& made, rt::MeshId id, Mesh& mesh)
{
    if (live_buffer(state, object(mesh.geometry.vertices)) != nullptr &&
        (mesh.geometry.indices == nullptr || live_buffer(state, object(mesh.geometry.indices)) != nullptr)) {
        return true;
    }
    get_log("vulkan: ray tracing: mesh %u's buffers were released before it was - left out", id);
    forget_mesh(state, made, &mesh);
    mesh.refused = true;
    mesh.built = false;
    return false;
}

// (round OM - vulkan_rt_micromaps.h) A mesh's build takes the micromap it wants (wanted: a new key from plan_micromaps;
// else its micromap's key - baked again, its UVs may have been rewritten), made now and attached to the build; none when
// it wants none, can't have one (dynamic, its corners unknown) or its micromap can't be made (that key not asked again).
void attach_micromap(Backend& state, Mesh& mesh, const std::vector<uint32_t>& corners, BuildJob* job)
{
    const MicromapKey key = mesh.wanted.mode != MicromapMode::kNone ? mesh.wanted : mesh.micromap.key;
    const uint64_t writes = mesh.wanted.mode != MicromapMode::kNone ? mesh.wanted_writes : mesh.micromap.vertex_writes;
    mesh.wanted = MicromapKey{};
    if (key.mode == MicromapMode::kNone || !micromaps_on() || mesh.geometry.dynamic || corners.empty() ||
        key == mesh.micromap_refused) {
        micromap_retire(state, &mesh.micromap);
        return;
    }
    Buffer* const vertices = live_buffer(state, object(mesh.geometry.vertices));
    if (vertices == nullptr) {
        micromap_retire(state, &mesh.micromap);
        return;
    }
    const MaterialTable::TextureInfo texture = state.materials.texture_info(key.material);
    const uint32_t level = micromap_level(written_bytes(vertices), mesh.geometry, corners, texture.width, texture.height);
    if (!micromap_prepare(state, &mesh.micromap, key, mesh.triangles, level)) {
        mesh.micromap_refused = key;
        return;
    }
    mesh.micromap.vertex_writes = writes;
    job->attach = micromap_attach(mesh.micromap);
    job->attached = true;
    job->attach.triangles.pUsageCounts = &job->attach.usage;
    job->geometry.geometry.triangles.pNext = &job->attach.triangles;
    job->info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DISABLE_OPACITY_MICROMAPS_EXT;
}

bool alpha_tested_for(const Scene& made, const rt::Instance& given);

// (round OM) Which meshes want a micromap baked this frame: each static mesh's first instance that can take one (its
// material known, micromap_mode) - unless the mesh's micromap is another instance's (another material or mode) - its key
// now against the one its micromap has. The keys are looked at again only when the inputs moved since the last frame
// (a static buffer written, a texture's level 0 uploaded, the material table changed) or the mesh has none yet; a
// vertex buffer not written since keeps its alpha hash. A mesh whose key changed is built again (its build bakes).
void plan_micromaps(Backend& state, Scene& made, const rt::FrameRecord& record)
{
    if (!micromaps_on()) {
        return;
    }
    const uint64_t changes = state.materials.changes();
    const bool look_again = made.micromap_writes != state.baked_input_writes || made.micromap_changes != changes;
    made.micromap_writes = state.baked_input_writes;
    made.micromap_changes = changes;
    const uint64_t round = ++made.micromap_round;
    // the verdicts in: a micromap that decides too little is dropped - its mesh built again without it, its key not
    // asked again
    std::erase_if(made.micromap_verdicts, [&](rt::MeshId id) {
        const auto found = made.meshes.find(id);
        if (found == made.meshes.end() || found->second.micromap.handle == VK_NULL_HANDLE) {
            return true;
        }
        Mesh& mesh = found->second;
        const MicromapVerdict verdict = micromap_verdict(state, &mesh.micromap);
        if (verdict == MicromapVerdict::kDropped) {
            mesh.micromap_refused = mesh.micromap.key;
            mesh.wanted = MicromapKey{};
            mesh.needs_build = true;
        }
        return verdict != MicromapVerdict::kWaiting;
    });
    for (const rt::Instance& given : record.instances) {
        if ((given.flags & rt::kDrawnApart) != 0U) {
            continue; // (round PG: an object's - never a micromap)
        }
        const auto found = made.meshes.find(given.mesh);
        if (found == made.meshes.end()) {
            continue;
        }
        Mesh& mesh = found->second;
        if (mesh.refused || mesh.geometry.dynamic || mesh.micromap_round == round) {
            continue;
        }
        const MicromapKey& have = mesh.micromap.key;
        if (have.mode != MicromapMode::kNone && !look_again) {
            mesh.micromap_round = round;
            continue;
        }
        const InstanceShape shape = shape_of(given, alpha_tested_for(made, given));
        const MicromapMode mode = micromap_mode(given, shape.mask, shape.opaque);
        if (mode == MicromapMode::kNone || !made.alpha_refs.contains(given.material) ||
            (have.mode != MicromapMode::kNone && (have.material != given.material || have.mode != mode))) {
            continue; // (another instance may want it - or owns it)
        }
        mesh.micromap_round = round;
        Buffer* const vertices = live_buffer(state, object(mesh.geometry.vertices));
        if (vertices == nullptr || vertices->dynamic) {
            continue;
        }
        MicromapKey key = micromap_key(state, given.material, mode);
        const uint32_t vertex_count = mesh.built ? mesh.max_vertex + 1 : mesh.geometry.vertex_count;
        if (have.mode != MicromapMode::kNone && vertices->writes == mesh.micromap.vertex_writes) {
            key.alpha_hash = have.alpha_hash;
        } else if (mesh.hashed && vertices->writes == mesh.hashed_writes && vertex_count == mesh.hashed_vertices) {
            key.alpha_hash = mesh.hashed_alpha;
        } else {
            key.alpha_hash = micromap_alpha_hash(written_bytes(vertices), mesh.geometry, vertex_count);
            mesh.hashed_alpha = key.alpha_hash;
            mesh.hashed_writes = vertices->writes;
            mesh.hashed_vertices = vertex_count;
            mesh.hashed = true;
        }
        if (key == have) {
            mesh.micromap.vertex_writes = vertices->writes;
            continue;
        }
        if (key == mesh.micromap_refused) {
            continue;
        }
        mesh.wanted = key;
        mesh.wanted_writes = vertices->writes;
        mesh.needs_build = true;
    }
}

// A mesh's build or refit made ready (its structure made when it needs one); false when there is none to record.
bool plan_job(Backend& state, Scene& made, rt::MeshId id, Mesh& mesh, MeshWork work, BuildJob* job)
{
    if (!buffers_live(state, made, id, mesh)) {
        return false;
    }
    const bool rebuild = work == MeshWork::kBuild;
    std::vector<uint32_t> corners; // (round OM: a micromap's level)
    const bool micromap_due = micromaps_on() && !mesh.geometry.dynamic &&
                              (mesh.wanted.mode != MicromapMode::kNone || mesh.micromap.key.mode != MicromapMode::kNone);
    if (mesh.needs_build) {
        std::vector<uint32_t> list;
        const std::string problem = plan_mesh(state, &mesh, &list, micromap_due ? &corners : nullptr);
        if (!problem.empty()) {
            get_log("vulkan: ray tracing: mesh %u left out: %s", id, problem.c_str());
            mesh.refused = true;
            mesh.needs_build = false;
            return false;
        }
        if (!list.empty() && !make_list_indices(state, made, &mesh, list)) {
            return false;
        }
    }
    job->mesh = &mesh;
    job->id = id;
    job->geometry = triangles_of(state, mesh);
    job->info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    job->info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    job->info.flags = blas_flags(mesh);
    job->info.mode =
        rebuild ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
    job->info.geometryCount = 1;
    job->info.pGeometries = &job->geometry;
    job->range = {.primitiveCount = mesh.triangles, .primitiveOffset = 0, .firstVertex = 0, .transformOffset = 0};
    if (rebuild) {
        attach_micromap(state, mesh, corners, job); // (round OM)
    }
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(made.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &job->info,
                                            &mesh.triangles, &sizes);
    if (rebuild) {
        release_query(made, &mesh);
        if (mesh.blas.memory.bytes < sizes.accelerationStructureSize || mesh.compacted) {
            retire_structure(state, &mesh.blas);
            if (!make_structure(state, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes.accelerationStructureSize,
                                &mesh.blas)) {
                get_log("vulkan: ray tracing: no memory for mesh %u's structure (%llu bytes)", id,
                        static_cast<unsigned long long>(sizes.accelerationStructureSize));
                mesh.built = false;
                return false;
            }
        }
        job->scratch = sizes.buildScratchSize;
        job->compact = !mesh.geometry.dynamic && made.queries != VK_NULL_HANDLE;
        made.stats.rebuilt_after_refits += mesh.needs_build ? 0 : 1; // (a skinned mesh's, its refits used up)
        mesh.refits = 0;
        mesh.compacted = false;
        mesh.built_bytes = mesh.blas.memory.bytes;
        ++made.stats.builds;
    } else {
        job->info.srcAccelerationStructure = mesh.blas.handle;
        job->scratch = sizes.updateScratchSize;
        ++mesh.refits;
        ++made.stats.refits;
    }
    job->info.dstAccelerationStructure = mesh.blas.handle;
    mesh.needs_build = false;
    mesh.needs_refit = false;
    mesh.built = true;
    return true;
}

// Whether an instance's alpha test can reject anything: flagged kAlphaTested, and its material's reference above the
// lowest - the game's materials nearly all test against 1 of 255, which passes every texel drawn, so they are opaque
// casters (a material not given yet: as flagged; material 0, untextured: never).
bool alpha_tested_for(const Scene& made, const rt::Instance& given)
{
    if ((given.flags & rt::kAlphaTested) == 0 || given.material == 0) {
        return false;
    }
    const auto found = made.alpha_refs.find(given.material);
    return found == made.alpha_refs.end() || found->second > kLeastAlphaRef;
}

// (R5's reflections) A device address as the GLSL's uvec2.
std::array<uint32_t, 2> address_words(VkDeviceAddress address)
{
    constexpr uint32_t kWordBits = 32;
    return {static_cast<uint32_t>(address), static_cast<uint32_t>(address >> kWordBits)};
}

// (R5's reflections) An instance's row of the geometry table: its mesh's buffers as they are now (their current
// memory, kept by this frame's submission) - nothing (not live) when the mesh isn't built. `sources` (round PERSIST):
// the buffers it named and their versions, when given.
GeometryRecord geometry_record_of(Backend& state, const Scene& made, const rt::Instance& given, const Mesh* mesh,
                                  RowSources* sources = nullptr)
{
    if (sources != nullptr) {
        *sources = {};
    }
    const auto named = [sources](std::size_t which, Buffer* buffer) {
        if (sources != nullptr) {
            core::at(sources->buffers, which) = buffer;
            core::at(sources->versions, which) = buffer->current;
        }
    };
    GeometryRecord row;
    if (mesh == nullptr || !mesh->built) {
        return row;
    }
    const rt::Geometry& geometry = mesh->geometry;
    Buffer* const vertices = live_buffer(state, object(geometry.vertices));
    if (vertices == nullptr) {
        return row;
    }
    // (round GF) every version named here is held for the whole frame (vulkan_frames.h): its passes read it by address
    // after a read-back has finished the frame part-way, so a discard must not hand it out again before the frame ends
    const uint64_t serial = state.frames.serial();
    const uint64_t frame = state.frames.frame();
    const auto hold = [serial, frame](BufferVersion& version) {
        version.last_use = std::max(version.last_use, serial);
        version.held_frame = std::max(version.held_frame, frame);
    };
    BufferVersion& vertex_version = current_version(vertices);
    hold(vertex_version);
    named(0, vertices);
    row.vertex_address = address_words(address_of(made.device, vertex_version.memory));
    row.vertex_offset = geometry.vertex_offset;
    row.stride = geometry.vertex_stride;
    row.position_offset = geometry.position_offset;
    row.flags = kGeometryLive;
    // (round GF - bounds) the triangles and the vertices the shaders may read through the record
    row.triangles = mesh->triangles;
    row.vertices = vertex_version.memory.bytes > geometry.vertex_offset && geometry.vertex_stride > 0
                       ? static_cast<uint32_t>((vertex_version.memory.bytes - geometry.vertex_offset) /
                                               geometry.vertex_stride)
                       : 0;
    // (the attributes are read a word at a time: one not on a 4-byte boundary is left out)
    if (geometry.uv_format == rt::kUvFloat2 && geometry.uv_offset % kFloatBytes == 0 &&
        geometry.uv_offset + (2 * kFloatBytes) <= geometry.vertex_stride) {
        row.uv_offset = geometry.uv_offset;
        row.flags |= kGeometryUv;
        uint32_t sets = std::clamp<uint32_t>(geometry.uv_sets, 1, kGeometryUvSetsMask);
        while (sets > 1 && geometry.uv_offset + (sets * 2 * kFloatBytes) > geometry.vertex_stride) {
            --sets; // (only the sets within the vertex)
        }
        row.flags |= sets << kGeometryUvSetsShift;
    }
    if (geometry.colour_format == rt::kColourA8R8G8B8 && geometry.colour_offset % kFloatBytes == 0 &&
        geometry.colour_offset + kFloatBytes <= geometry.vertex_stride) {
        row.colour_offset = geometry.colour_offset;
        row.flags |= kGeometryColour;
    }
    if (geometry.normal_format == rt::kNormalFloat3 && geometry.normal_offset % kFloatBytes == 0 &&
        geometry.normal_offset + (3 * kFloatBytes) <= geometry.vertex_stride) {
        row.normal_offset = geometry.normal_offset;
        row.flags |= kGeometryNormal;
    }
    // (round RAMP1) a mesh without normals in its vertices: its stream of them (render_pc/mesh_normals.h)
    if ((row.flags & kGeometryNormal) == 0U && geometry.normal_stream != nullptr) {
        Buffer* const normals = live_buffer(state, object(geometry.normal_stream));
        if (normals != nullptr) {
            constexpr VkDeviceSize kNormalBytes = VkDeviceSize{3} * kFloatBytes;
            BufferVersion& normal_version = current_version(normals);
            hold(normal_version);
            named(3, normals);
            row.normal_address = address_words(address_of(made.device, normal_version.memory));
            row.normal_vertices = static_cast<uint32_t>(normal_version.memory.bytes / kNormalBytes);
            row.flags |= kGeometryNormalStream;
        }
    }
    if (mesh->list_indices.buffer != VK_NULL_HANDLE) {
        row.index_address = address_words(address_of(made.device, mesh->list_indices));
        row.flags |= kGeometryIndex32;
    } else if (geometry.indices != nullptr) {
        Buffer* const indices = live_buffer(state, object(geometry.indices));
        if (indices == nullptr) {
            return GeometryRecord{};
        }
        BufferVersion& index_version = current_version(indices);
        hold(index_version);
        named(1, indices);
        row.index_address = address_words(address_of(made.device, index_version.memory));
        const uint32_t index_bytes = geometry.indices_32bit ? kIndex32Bytes : kIndex16Bytes;
        row.index_offset = geometry.index_offset * index_bytes;
        row.flags |= geometry.indices_32bit ? kGeometryIndex32 : 0U;
        // (round GF - bounds) a list's triangles within the index buffer as it is
        const VkDeviceSize held = index_version.memory.bytes > row.index_offset
                                      ? (index_version.memory.bytes - row.index_offset) / (index_bytes * kListCorners)
                                      : 0;
        row.triangles = static_cast<uint32_t>(std::min<VkDeviceSize>(row.triangles, held));
    }
    row.instance_flags = given.flags;
    // (round LD2) the world's light store (light_store.h: its flags and emission), read by the light list and the passes
    const auto stream = made.light_streams.find(given.mesh);
    if (stream != made.light_streams.end()) {
        Buffer* const light = live_buffer(state, object(stream->second));
        if (light != nullptr) {
            BufferVersion& light_version = current_version(light);
            hold(light_version);
            named(2, light);
            row.light_address = address_words(address_of(made.device, light_version.memory));
            row.light_vertices = static_cast<uint32_t>(light_version.memory.bytes / rt::kStoreBytes);
            row.flags |= kGeometryLight;
            // (round SUBPIX) the emission map its store's emission is read through (its slot taken when it was given)
            if (const auto map = made.emission_maps.find(given.mesh); map != made.emission_maps.end()) {
                row.emission_slot = state.materials.slot_of(map->second);
            }
        }
    }
    return row;
}

// (round PERSIST) The scene's row inputs changed: every kept row is made again at its next use.
void rows_changed(Scene& made)
{
    ++made.rows_generation;
    ++made.stats.rows_generations;
}

// (round PERSIST) A mesh's kept row marked to be made again (its Mesh registered again, its geometry replaced, removed).
void row_stale(Scene& made, rt::MeshId mesh)
{
    if (const auto found = made.mesh_rows.find(mesh); found != made.mesh_rows.end()) {
        found->second.stale = true;
        found->second.mesh = nullptr; // (never followed again: a removed Mesh is gone)
    }
}

// (round PERSIST) Whether a kept row is still what geometry_record_of would make now: not marked stale, the scene's row
// inputs the same, its Mesh as built, with the same triangles and strip list, and each buffer it names at the same
// version.
bool row_current(const Scene& made, const Scene::MeshRow& kept)
{
    if (kept.stale || kept.generation != made.rows_generation || made.rows_mode == SceneRowsMode::kOff) {
        return false;
    }
    const Mesh* const mesh = kept.mesh;
    if (mesh != nullptr && (mesh->built != kept.built || mesh->triangles != kept.triangles ||
                            mesh->list_indices.buffer != kept.list)) {
        return false;
    }
    for (std::size_t i = 0; i < kept.sources.buffers.size(); ++i) {
        const Buffer* const buffer = core::at(kept.sources.buffers, i);
        if (buffer != nullptr && buffer->current != core::at(kept.sources.versions, i)) {
            return false;
        }
    }
    return true;
}

// (round PERSIST) A mesh's row for this frame: kept (its buffer versions held again for this frame, as geometry_record_of
// holds them) or made again.
void mesh_row(Backend& state, Scene& made, const rt::Instance& given, Scene::MeshRow* kept)
{
    if (row_current(made, *kept)) {
        const uint64_t serial = state.frames.serial();
        const uint64_t frame = state.frames.frame();
        for (std::size_t i = 0; i < kept->sources.buffers.size(); ++i) {
            Buffer* const buffer = core::at(kept->sources.buffers, i);
            if (buffer != nullptr) {
                BufferVersion& version = core::at(buffer->versions, core::at(kept->sources.versions, i));
                version.last_use = std::max(version.last_use, serial);
                version.held_frame = std::max(version.held_frame, frame);
            }
        }
        ++made.stats.rows_kept;
        if (made.rows_mode == SceneRowsMode::kCheck) {
            // (instance_flags aside: each instance's own is set over the row's - write_instances)
            GeometryRecord again = geometry_record_of(state, made, given, kept->mesh);
            again.instance_flags = kept->row.instance_flags;
            ++made.stats.rows_checked;
            // (their bytes: what the device reads)
            const bool same = std::ranges::equal(std::as_bytes(std::span(&again, 1)), std::as_bytes(std::span(&kept->row, 1)));
            made.stats.rows_differing += same ? 0U : 1U;
        }
        return;
    }
    const auto found = made.meshes.find(given.mesh);
    kept->mesh = found == made.meshes.end() ? nullptr : &found->second;
    kept->row = geometry_record_of(state, made, given, kept->mesh, &kept->sources);
    kept->stale = false;
    kept->generation = made.rows_generation;
    kept->built = kept->mesh != nullptr && kept->mesh->built;
    kept->triangles = kept->mesh != nullptr ? kept->mesh->triangles : 0U;
    kept->list = kept->mesh != nullptr ? kept->mesh->list_indices.buffer : VK_NULL_HANDLE;
    ++made.stats.rows_made;
}

// (round PERSIST - the persistent instance data with dirty ranges: the instances and rows a slot's buffer holds already
// left as they are, only the runs that differ written and flushed) `items` into a frame slot's mapped buffer, from byte
// `skip`; `written`: the slot's copy of what it holds (made to match). The bytes written (with kOff every one).
template <class Item>
std::size_t write_changed(Backend& state, const DeviceBuffer& buffer, std::size_t skip, std::span<const Item> items,
                          std::vector<Item>* written, bool whole)
{
    constexpr std::size_t kRun = 32; // items compared at a time
    const std::span<uint8_t> into(static_cast<uint8_t*>(buffer.mapped), static_cast<std::size_t>(buffer.bytes));
    const std::size_t kept = whole ? 0 : std::min(written->size(), items.size());
    written->resize(std::max(written->size(), items.size()));
    std::size_t dirty_from = items.size(); // (the run being gathered: its first item - none open)
    std::size_t bytes = 0;
    const auto flush_run = [&](std::size_t end) {
        if (dirty_from < end) {
            const std::size_t from = skip + (dirty_from * sizeof(Item));
            const std::size_t count = (end - dirty_from) * sizeof(Item);
            std::memcpy(into.subspan(from, count).data(), items.subspan(dirty_from, end - dirty_from).data(), count);
            state.memory.flush(buffer, from, count);
            bytes += count;
        }
        dirty_from = items.size();
    };
    for (std::size_t at = 0; at < items.size(); at += kRun) {
        const std::size_t end = std::min(items.size(), at + kRun);
        const std::size_t size = (end - at) * sizeof(Item);
        const std::span<Item> held = std::span(*written).subspan(at, end - at);
        const bool same = end <= kept && std::memcmp(items.subspan(at, end - at).data(), held.data(), size) == 0;
        if (same) {
            flush_run(at);
            continue;
        }
        std::memcpy(held.data(), items.subspan(at, end - at).data(), size);
        dirty_from = std::min(dirty_from, at);
    }
    flush_run(items.size());
    return bytes;
}

// The record's instances written for the frame's TLAS (and their meshes kept for the probe), and the geometry table.
void write_instances(Backend& state, Scene& made, FrameScene& frame, const rt::FrameRecord& record)
{
    frame.meshes.clear();
    frame.meshes.reserve(record.instances.size());
    frame.reflective = 0;
    // (round PG: the scene's own, kept from frame to frame - no new memory a frame)
    std::vector<VkAccelerationStructureInstanceKHR>& instances = made.instance_scratch;
    instances.clear();
    instances.reserve(record.instances.size());
    std::vector<GeometryRecord>& rows = made.row_scratch;
    rows.clear();
    rows.reserve(record.instances.size());
    // (the objects' shadows) the objects' lights, each where its instances' rows point
    const std::size_t lights = std::min(record.object_lights.size(), static_cast<std::size_t>(frame.capacity));
    const std::span<float> light_floats(static_cast<float*>(frame.object_lights.mapped), lights * kObjectLightFloats);
    for (std::size_t i = 0; i < lights; ++i) {
        const rt::ObjectLight& light = core::at(record.object_lights, i);
        std::size_t at = i * kObjectLightFloats;
        const std::array<float, 3> flags{light.linear ? 1.0F : 0.0F, 0.0F, 0.0F}; // (round O)
        for (const std::array<float, 3>* part : {&light.ambient, &light.key, &light.key_direction, &light.fill,
                                                &light.fill_direction, &light.local, &light.local_direction, &flags}) {
            for (const float value : *part) {
                core::at(light_floats, at++) = value;
            }
        }
    }
    if (lights > 0) {
        state.memory.flush(frame.object_lights, 0, lights * kObjectLightFloats * sizeof(float));
    }
    const VkDeviceAddress lights_address =
        lights > 0 ? address_of(made.device, frame.object_lights) : VkDeviceAddress{0};
    // (round WAVES) the water bodies' waves, each where its instances' rows point
    const std::size_t waters = std::min(record.water_surfaces.size(), static_cast<std::size_t>(frame.capacity));
    const std::span<float> water_floats(static_cast<float*>(frame.water_surfaces.mapped), waters * kWaterSurfaceFloats);
    // (round MIST - one water surface for every ray) the waves' clock (the view's game seconds, as the water shader's),
    // whether the ripple texture is in the material table's slot (kWaterRipplesSlot - the rays read it there), the rain's
    // rings' cell (the water shader's: its rate's)
    if (waters > 0) {
        VkDescriptorImageInfo ripples{};
        state.materials.set_water_ripples(water_ripples_descriptor_locked(state, &ripples) ? ripples.imageView
                                                                                           : VK_NULL_HANDLE);
    }
    const double rain_rate = rain::settings().rate;
    const std::array<float, 4> clock{static_cast<float>(record.water_seconds),
                                     state.materials.water_ripples_shown() ? 1.0F : 0.0F,
                                     rain_rate > 0.0 ? static_cast<float>(rain::ripples_of(rain_rate).cell) : 0.0F, 0.0F};
    for (std::size_t i = 0; i < waters; ++i) {
        const rt::WaterSurface& water = core::at(record.water_surfaces, i);
        std::size_t at = i * kWaterSurfaceFloats;
        const std::array<float, 4> last{core::at(water.wind, 0), core::at(water.wind, 1), water.rain, 0.0F};
        for (const std::array<float, 4>* part : {&water.slopes, &water.speeds, &water.sea, &last, &clock}) {
            for (const float value : *part) {
                core::at(water_floats, at++) = value;
            }
        }
    }
    if (waters > 0) {
        state.memory.flush(frame.water_surfaces, 0, waters * kWaterSurfaceFloats * sizeof(float));
    }
    const VkDeviceAddress waters_address =
        waters > 0 ? address_of(made.device, frame.water_surfaces) : VkDeviceAddress{0};
    // (round PG) a mesh's row made once a frame - every instance of it has the same one but for its flags)
    // (round CPU: in the scene's map, kept from frame to frame - Scene::mesh_rows)
    // (round PERSIST: made again only when its inputs changed - mesh_row)
    const uint64_t now = ++made.rows_made;
    constexpr uint64_t kRowsKept = 600; // calls a row unused is kept for
    if (now % kRowsKept == 0) {
        std::erase_if(made.mesh_rows, [now](const auto& kept) { return kept.second.used + kRowsKept < now; });
        made.places.clear(); // (they may name rows just dropped)
    }
    const uint64_t slots = state.materials.slot_changes();
    if (slots != made.slots_seen) {
        made.slots_seen = slots;
        rows_changed(made);
    }
    if (made.places.size() < record.instances.size()) {
        made.places.resize(record.instances.size());
    }
    // (the run of instances of one mesh and material before: no lookups)
    Scene::MeshRow* last_row = nullptr;
    rt::MeshId last_mesh = 0;
    uint64_t last_material = std::numeric_limits<uint64_t>::max();
    bool last_reflective = false;
    bool last_tested = false;
    uint32_t last_flags = 0;
    // (round NOBIAS3) the keys of what a scan of the instances' triangles reads (SceneView::live_key / light_key)
    constexpr uint64_t kKeyBasis = 1469598103934665603ULL;
    constexpr uint64_t kKeyPrime = 1099511628211ULL;
    uint64_t live_key = kKeyBasis;
    uint64_t light_key = kKeyBasis;
    uint64_t place = 0;
    for (const rt::Instance& given : record.instances) {
        Scene::Place& at = core::at(made.places, static_cast<std::size_t>(place));
        if (last_row == nullptr || given.mesh != last_mesh) {
            // (round PERSIST) the place's row of the frame before when it is the same mesh's (the world recorded in the
            // same order each frame) - else found by its id
            Scene::MeshRow& kept = at.row != nullptr && at.mesh == given.mesh ? *at.row : made.mesh_rows[given.mesh];
            if (kept.used != now) {
                kept.used = now;
                mesh_row(state, made, given, &kept);
            }
            last_row = &kept;
            last_mesh = given.mesh;
        }
        at.mesh = given.mesh;
        at.row = last_row;
        if (given.material != last_material || given.flags != last_flags) {
            last_material = given.material;
            last_flags = given.flags;
            // (round PERSIST) the place's facts of the frame before when its material, flags and the materials' facts are
            // the same
            if (at.generation == made.materials_generation && at.material == given.material && at.flags == given.flags &&
                made.rows_mode != SceneRowsMode::kOff) {
                last_reflective = at.reflective;
                last_tested = at.tested;
            } else {
                last_reflective = made.reflective.contains(given.material);
                last_tested = alpha_tested_for(made, given);
            }
        }
        at.material = given.material;
        at.flags = given.flags;
        at.generation = made.materials_generation;
        at.reflective = last_reflective;
        at.tested = last_tested;
        const Mesh* const mesh = last_row->mesh;
        instances.push_back(instance_of(given, mesh, last_tested));
        frame.meshes.push_back(given.mesh);
        rows.push_back(last_row->row);
        if ((rows.back().flags & kGeometryLive) != 0) {
            rows.back().instance_flags = given.flags;
        }
        if ((rows.back().flags & kGeometryLive) != 0 && given.light < lights) {
            constexpr VkDeviceAddress kLightBytes = kObjectLightFloats * sizeof(float);
            rows.back().object_light_address = address_words(lights_address + (VkDeviceAddress{given.light} * kLightBytes));
            rows.back().flags |= kGeometryObjectLight;
        }
        if ((rows.back().flags & kGeometryLive) != 0 && given.water < waters) {
            constexpr VkDeviceAddress kWaterBytes = kWaterSurfaceFloats * sizeof(float);
            rows.back().water_address = address_words(waters_address + (VkDeviceAddress{given.water} * kWaterBytes));
            rows.back().flags |= kGeometryWater;
        }
        if ((rows.back().flags & kGeometryLive) != 0 && last_reflective) {
            ++frame.reflective;
        }
        const GeometryRecord& row = rows.back();
        if ((row.flags & kGeometryLive) != 0 && (given.flags & rt::kWorld) != 0U) {
            live_key = (live_key ^ (place * 2U + 1U)) * kKeyPrime;
            live_key = (live_key ^ row.triangles) * kKeyPrime;
        }
        if ((row.flags & kGeometryLive) != 0 && (row.flags & kGeometryLight) != 0) {
            light_key = (light_key ^ (place * 2U + 1U)) * kKeyPrime;
            light_key = (light_key ^ given.mesh) * kKeyPrime;
            light_key = (light_key ^ row.light_vertices) * kKeyPrime;
        }
        ++place;
    }
    frame.live_key = live_key;
    frame.light_key = light_key;
    // (round PACE) the table's frame constants - the frame's pre-exposure, one value every relit hit reads (it was each
    // relit row's, every such row written again each frame)
    const GeometryFrame constants{.light_exposure = rt::frame_pre_exposure()};
    std::memcpy(frame.geometry.mapped, &constants, sizeof(constants));
    state.memory.flush(frame.geometry, 0, sizeof(constants));
    if (instances.empty()) {
        return;
    }
    // (round PERSIST) written where the slot's buffers hold something else (write_changed) - after the frame constants
    const bool whole = made.rows_mode == SceneRowsMode::kOff;
    const std::size_t row_bytes = rows.size() * sizeof(GeometryRecord);
    made.stats.rows_bytes += row_bytes;
    made.stats.rows_bytes_written +=
        write_changed<GeometryRecord>(state, frame.geometry, kGeometryFrameBytes, rows, &frame.written_rows, whole);
    const std::size_t bytes = instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
    const auto skip = static_cast<std::size_t>(frame.instances_address - address_of(made.device, frame.instances));
    made.stats.instance_bytes += bytes;
    made.stats.instance_bytes_written += write_changed<VkAccelerationStructureInstanceKHR>(
        state, frame.instances, skip, instances, &frame.written_instances, whole);
    if (made.rows_mode == SceneRowsMode::kCheck) {
        // (the slot's buffers as the frame's arrays, every byte - what was left as it was held them already)
        const std::span<const uint8_t> held(static_cast<const uint8_t*>(frame.instances.mapped),
                                            static_cast<std::size_t>(frame.instances.bytes));
        const std::span<const uint8_t> table(static_cast<const uint8_t*>(frame.geometry.mapped),
                                             static_cast<std::size_t>(frame.geometry.bytes));
        made.stats.rows_differing +=
            std::memcmp(table.subspan(kGeometryFrameBytes, row_bytes).data(), rows.data(), row_bytes) != 0 ? 1U : 0U;
        made.stats.rows_differing += std::memcmp(held.subspan(skip, bytes).data(), instances.data(), bytes) != 0 ? 1U : 0U;
    }
}

// The scratch the jobs' batches need: all of theirs up to kScratchBatchBytes, and at least the largest one's.
VkDeviceSize scratch_for(const Scene& made, const std::vector<BuildJob>& jobs)
{
    VkDeviceSize total = 0;
    VkDeviceSize largest = 0;
    for (const BuildJob& job : jobs) {
        const VkDeviceSize needed = align_up(job.scratch, made.scratch_alignment);
        total += needed;
        largest = std::max(largest, needed);
    }
    return std::max(std::min(total, kScratchBatchBytes), largest);
}

// The compactions' copies (old structure into the smaller one in the mesh's place), the old ones retired.
void record_compactions(Backend& state, Scene& made, VkCommandBuffer commands,
                        std::vector<std::pair<Mesh*, Structure>>& copies)
{
    for (auto& [mesh, old] : copies) {
        const VkCopyAccelerationStructureInfoKHR copy{.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR,
                                                      .pNext = nullptr,
                                                      .src = old.handle,
                                                      .dst = mesh->blas.handle,
                                                      .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR};
        vkCmdCopyAccelerationStructureKHR(commands, &copy);
        retire_structure(state, &old);
    }
}

// The static builds' compacted sizes asked for (after the builds' barrier), each query reset first; read at a later
// frame once this submission has run (collect_compactions).
void ask_compacted_size(Backend& state, Scene& made, VkCommandBuffer commands, Mesh* mesh)
{
    mesh->query = made.free_queries.back();
    made.free_queries.pop_back();
    mesh->query_serial = state.frames.serial();
    vkCmdResetQueryPool(commands, made.queries, mesh->query, 1);
    vkCmdWriteAccelerationStructuresPropertiesKHR(commands, 1, &mesh->blas.handle,
                                                  VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, made.queries,
                                                  mesh->query);
}

void ask_compacted_sizes(Backend& state, Scene& made, VkCommandBuffer commands, const std::vector<BuildJob>& jobs)
{
    for (const BuildJob& job : jobs) {
        if (!job.compact) {
            continue;
        }
        if (made.free_queries.empty()) {
            if (!job.mesh->compaction_wanted) {
                job.mesh->compaction_wanted = true; // (asked for at a later frame, once queries are free)
                ++made.compactions_wanted;
            }
            continue;
        }
        if (job.mesh->compaction_wanted) {
            job.mesh->compaction_wanted = false;
            --made.compactions_wanted;
        }
        ask_compacted_size(state, made, commands, job.mesh);
    }
    // the ones built at earlier frames while every query was in use (their builds have been waited for: the barrier
    // before the first build of this frame)
    for (auto& [id, mesh] : made.meshes) {
        if (made.compactions_wanted == 0 || made.free_queries.empty()) {
            break;
        }
        if (!mesh.compaction_wanted || mesh.query_serial != kNoQuery) {
            continue;
        }
        mesh.compaction_wanted = false;
        --made.compactions_wanted;
        if (mesh.built && !mesh.compacted && !mesh.geometry.dynamic && !mesh.refused) {
            ask_compacted_size(state, made, commands, &mesh);
        }
    }
}

void begin_scene_frame(Backend& state, Scene& made, const rt::FrameRecord& record)
{
    // (round SLOT) the frame's slot asked for first: the frame's scene is recorded into it, and what it reads of the
    // device's finished work (the compactions' sizes) is then as of the slot's wait - the frame-latency wait at the
    // frame's start (begin_scene) in the game; here when a frame's scene comes before it (a check's frame)
    const uint32_t slot = state.frames.slot_index();
    std::vector<std::pair<Mesh*, Structure>> copies;
    collect_compactions(state, made, &copies);
    plan_micromaps(state, made, record); // (round OM)

    // the builds and refits due
    std::vector<BuildJob> jobs;
    for (auto& [id, mesh] : made.meshes) {
        const MeshWork work = work_for(mesh, copies);
        BuildJob job;
        if (work != MeshWork::kNone && plan_job(state, made, id, mesh, work, &job)) {
            jobs.push_back(job);
        }
    }

    // the instances
    FrameScene& frame = core::at(made.frames, slot);
    const auto count = static_cast<uint32_t>(record.instances.size());
    if (!ensure_frame_scene(state, made, &frame, count)) {
        get_log("vulkan: ray tracing: no memory for a TLAS of %u instances", count);
        frame.built = false;
        made.any_built = false;
        rt_shadows_set_scene_locked(VK_NULL_HANDLE);
        cel_set_scene_locked(VK_NULL_HANDLE); // (added by cel shading: its draws' ray queries)
        rt_effects_set_scene_locked(VK_NULL_HANDLE);
        rt_fog_set_scene_locked(VK_NULL_HANDLE);
        return;
    }
    write_instances(state, made, frame, record);
    // (round OM) the micromaps the builds attach, baked first
    std::vector<MicromapBake> bakes;
    for (const BuildJob& job : jobs) {
        if (job.attached) {
            bakes.push_back({.micromap = &job.mesh->micromap,
                             .geometry = geometry_record_of(state, made, rt::Instance{}, job.mesh)});
            made.micromap_verdicts.push_back(job.id); // (its verdict looked for from the next frame)
        }
    }

    VkAccelerationStructureGeometryKHR tlas_geometry{};
    tlas_geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    tlas_geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tlas_geometry.geometry.instances = VkAccelerationStructureGeometryInstancesDataKHR{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
        .pNext = nullptr,
        .arrayOfPointers = VK_FALSE,
        .data = {.deviceAddress = frame.instances_address}};
    VkAccelerationStructureBuildGeometryInfoKHR tlas_info{};
    tlas_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    tlas_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tlas_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    tlas_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    tlas_info.geometryCount = 1;
    tlas_info.pGeometries = &tlas_geometry;
    tlas_info.dstAccelerationStructure = frame.tlas.handle;
    VkAccelerationStructureBuildSizesInfoKHR tlas_sizes{};
    tlas_sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(made.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlas_info,
                                            &count, &tlas_sizes);
    const VkDeviceSize wanted =
        std::max({scratch_for(made, jobs), align_up(tlas_sizes.buildScratchSize, made.scratch_alignment),
                  std::min(micromap_scratch(bakes, made.scratch_alignment), kScratchBatchBytes)});
    if (!ensure_scratch(state, made, wanted)) {
        get_log("vulkan: ray tracing: no memory for %llu bytes of scratch", static_cast<unsigned long long>(wanted));
        for (const BuildJob& job : jobs) {
            job.mesh->needs_build = true; // (not built after all: tried again next frame)
            job.mesh->built = false;
        }
        frame.built = false;
        made.any_built = false;
        rt_shadows_set_scene_locked(VK_NULL_HANDLE);
        cel_set_scene_locked(VK_NULL_HANDLE); // (added by cel shading: its draws' ray queries)
        rt_effects_set_scene_locked(VK_NULL_HANDLE);
        rt_fog_set_scene_locked(VK_NULL_HANDLE);
        return;
    }

    // recorded in the stream, outside a pass: the inputs' writes (uploads, copies) and the reads of what is rebuilt
    // before; the compactions' copies and the builds; the compacted sizes asked for; the TLAS
    VkCommandBuffer commands = outside_pass(state);
    // (round GD: the builds a pass of their own for the GPU crash markers - vulkan_crash_markers.h)
    state.frames.mark({.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kRtScene});
    if (!bakes.empty()) { // (round OM: baked and built before the BLASes that take them - a barrier after)
        record_micromap_bakes(state, commands, bakes, made.scratch_address, made.scratch_bytes,
                              made.scratch_alignment);
    }
    barrier(commands,
            VK_PIPELINE_STAGE_TRANSFER_BIT | kBuildStage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, kBuildStage,
            VK_ACCESS_SHADER_READ_BIT | kStructureAccess);
    record_compactions(state, made, commands, copies);
    record_builds(made, commands, jobs);
    barrier(commands, kBuildStage, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, kBuildStage, kStructureAccess);
    ask_compacted_sizes(state, made, commands, jobs);
    tlas_info.scratchData = {.deviceAddress = made.scratch_address};
    const VkAccelerationStructureBuildRangeInfoKHR tlas_range{
        .primitiveCount = count, .primitiveOffset = 0, .firstVertex = 0, .transformOffset = 0};
    const VkAccelerationStructureBuildRangeInfoKHR* tlas_ranges = &tlas_range;
    vkCmdBuildAccelerationStructuresKHR(commands, 1, &tlas_info, &tlas_ranges);
    barrier(commands, kBuildStage, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, kAfterBuild,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    state.frames.mark({.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kRtScene, .end = true});
    rt_shadows_set_scene_locked(frame.tlas.handle); // (R4's pass traces this frame's TLAS)
    cel_set_scene_locked(frame.tlas.handle); // (added by cel shading: the draws' ray queries)
    rt_effects_set_scene_locked(frame.tlas.handle); // (R5's ambient occlusion too)
    rt_fog_set_scene_locked(frame.tlas.handle);     // (and the volumetric fog)
    frame.frame = record.frame;
    frame.count = count;
    frame.built = true;
    made.current = slot;
    made.any_built = true;
    ++made.stats.tlas_builds;
    made.stats.last_instances = count;
    made.changed = made.changed || !jobs.empty() || !copies.empty();
    // (round PACE) the sizes counted - a walk of every mesh - for the scene's line and the budget's, at most every
    // kLogSeconds, not each frame (nothing else reads them between: scene_stats counts afresh)
    const double now = seconds_now();
    const bool log_now = made.changed && now - made.last_log >= kLogSeconds;
    if (!log_now && now - made.last_counted < kLogSeconds) {
        return;
    }
    count_bytes(made);
    made.last_counted = now;
    if (log_now) {
        made.changed = false;
        log_scene(made, true);
    }
    if (!made.budget_logged && made.stats.blas_bytes + made.stats.tlas_bytes > kBudgetBytes) {
        made.budget_logged = true;
        get_log("vulkan: ray tracing: the acceleration structures passed %.0f MB",
                static_cast<double>(kBudgetBytes) / kMegabyte);
    }
}

// --- the RayTracing --------------------------------------------------------------------------------------------------

// A mesh registered (an id already registered let go of first) - under the lock.
void register_mesh(Backend& state, Scene& made, rt::MeshId mesh, const rt::Geometry& geometry)
{
    const auto found = made.meshes.find(mesh);
    if (found != made.meshes.end()) {
        forget_mesh(state, made, &found->second);
    }
    Mesh& entry = made.meshes[mesh];
    entry = Mesh{};
    entry.geometry = geometry;
    row_stale(made, mesh); // (round PERSIST)
}

void VulkanRayTracing::add_mesh(rt::MeshId mesh, const rt::Geometry& geometry)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    if (!made.installed || mesh == 0) {
        return;
    }
    register_mesh(state, made, mesh, geometry);
    ++made.stats.asked_new;
}

// The same triangles from other buffers (a skinned mesh's vertex buffers take turns; buffers made again): a built
// dynamic mesh keeps its BLAS - the next refit reads the new buffers, as mesh_changed says -, anything else is built
// again.
bool same_triangles(const rt::Geometry& before, const rt::Geometry& now)
{
    return before.dynamic && now.dynamic && before.strip == now.strip && before.indices_32bit == now.indices_32bit &&
           before.vertex_count == now.vertex_count && before.index_count == now.index_count &&
           before.vertex_stride == now.vertex_stride && before.position_offset == now.position_offset &&
           before.indices == now.indices && before.index_offset == now.index_offset;
}

void VulkanRayTracing::update_mesh(rt::MeshId mesh, const rt::Geometry& geometry)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    if (!made.installed || mesh == 0) {
        return;
    }
    const auto found = made.meshes.find(mesh);
    if (found != made.meshes.end() && found->second.built && !found->second.refused &&
        same_triangles(found->second.geometry, geometry)) {
        // (fixed for the skater's shadow) the same triangles in another buffer - a skinned mesh cycling its vertex
        // buffers, or one moved in an arena - hold a newer pose: refitted, as mesh_changed does. Before, only the
        // buffer was swapped and the structure kept the pose it was built with.
        found->second.geometry = geometry;
        row_stale(made, mesh); // (round PERSIST: its buffers' addresses, its attributes)
        if (geometry.rebuilt) {
            found->second.needs_build = true; // (round PG: another set of triangles in the same buffers' shape)
        } else {
            found->second.needs_refit = true;
        }
        return;
    }
    register_mesh(state, made, mesh, geometry);
    ++made.stats.asked_geometry;
}

void VulkanRayTracing::set_material(rt::MaterialId material, const rt::Material& surface)
{
    backend().materials.set(material, surface); // (the table's own lock)
    // (added for the surface reflections: reflective too where the table made it so by its texture's kind)
    const bool reflective = surface.reflectivity > 0.0F || backend().materials.record(material).reflectivity > 0.0F;
    {
        const std::scoped_lock lock(backend().mutex);
        scene().alpha_refs[material] = surface.alpha_ref;
        if (reflective) {
            scene().reflective.insert(material);
        } else {
            scene().reflective.erase(material);
        }
        ++scene().materials_generation; // (round PERSIST: the places' material facts made again)
    }
}

void VulkanRayTracing::remove_material(rt::MaterialId material)
{
    {
        const std::scoped_lock lock(backend().mutex);
        scene().alpha_refs.erase(material);
        scene().reflective.erase(material);
        ++scene().materials_generation;
    }
    backend().materials.remove(material);
}

rt::TexelAlpha VulkanRayTracing::texture_alpha(GpuTexture* texture) const
{
    const std::scoped_lock lock(backend().mutex);
    const std::optional<LevelAlpha> alpha = vulkan::texture_alpha(texture);
    if (!alpha) {
        return {};
    }
    return {.known = true, .least = alpha->least, .below = alpha->below, .texels = alpha->texels,
            .below_half = alpha->below_half, .partial = alpha->partial,
            .tiles = alpha->tiles, .partial_tiles = alpha->partial_tiles};
}

std::array<float, 4> VulkanRayTracing::texture_mean(GpuTexture* texture) const
{
    const std::scoped_lock lock(backend().mutex);
    return vulkan::texture_mean(texture).value_or(std::array<float, 4>{0.0F, 0.0F, 0.0F, 1.0F});
}

void VulkanRayTracing::remove_mesh(rt::MeshId mesh)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    const auto found = made.meshes.find(mesh);
    if (!made.installed || found == made.meshes.end()) {
        return;
    }
    forget_mesh(state, made, &found->second);
    made.meshes.erase(found);
    made.light_streams.erase(mesh);
    made.emission_maps.erase(mesh);
    row_stale(made, mesh); // (round PERSIST)
}

void VulkanRayTracing::set_light_stream(rt::MeshId mesh, GpuVertexBuffer* stream)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    if (!made.installed || mesh == 0) {
        return;
    }
    if (stream == nullptr) {
        made.light_streams.erase(mesh);
    } else {
        made.light_streams[mesh] = stream;
    }
    row_stale(made, mesh); // (round PERSIST)
}

void VulkanRayTracing::set_emission_map(rt::MeshId mesh, GpuTexture* map)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    if (!made.installed || mesh == 0) {
        return;
    }
    row_stale(made, mesh); // (round PERSIST)
    if (map == nullptr) {
        made.emission_maps.erase(mesh);
        return;
    }
    // (its slot taken now - written into the table's set before the frame that reads it)
    if (state.materials.texture_slot(map) != 0) {
        made.emission_maps[mesh] = map;
    }
}

void VulkanRayTracing::mesh_changed(rt::MeshId mesh)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    const auto found = made.meshes.find(mesh);
    if (!made.installed || found == made.meshes.end()) {
        return;
    }
    Mesh& entry = found->second;
    if (entry.geometry.dynamic && entry.geometry.rebuilt) {
        entry.needs_build = true; // (round PG: another set of triangles - built anew, the structure's memory kept)
        entry.refused = false;
    } else if (entry.geometry.dynamic && entry.built) {
        entry.needs_refit = true;
    } else {
        entry.needs_build = true; // (a static mesh's vertices rewritten: built again)
        entry.refused = false;
        ++made.stats.asked_written;
    }
}

void VulkanRayTracing::begin_frame(const rt::FrameRecord& record)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    if (!made.installed || !state.draws_made) {
        return;
    }
    // (round S2) a lighting cut shown (rt_daylight.h DayLight::cut - a time, a moon, a weather set; the world's light
    // made for it): what the temporal effects remember is another lighting's, at another pre-exposure - every history
    // starts again, seeded in this frame, as at a camera cut (vulkan_rt_history.h). The running clock is no cut.
    const uint64_t cut = rt::day_light().cut;
    if (cut != made.history_cut && !rt::cut_settling()) {
        made.history_cut = cut;
        restart_temporal_state_locked(state);
    }
    if (state.materials.ready() && !state.materials.make_visible(state)) {
        get_log("vulkan: ray tracing: the material table's changes couldn't be made visible (out of memory)");
    }
    begin_scene_frame(state, made, record);
}

// (added by the first frame) A new world's structures: the frame's scene, recorded before this, builds every one of them
// and the TLAS over them ahead of whatever traces them, on the device - so the first frame has them. (round FASTBOOT) Until
// then the builds were waited for here, and again for each turn of compactions: 0.2 s of a level's first frame with the
// game's thread idle. Now they run on the device while the game's thread goes on with the frame, and they are compacted as
// any frame's new structures are (collect_compactions), in the frames after it.
void VulkanRayTracing::new_world()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    const Scene& made = scene();
    if (!made.installed || !state.draws_made || !made.any_built) {
        return;
    }
    // (another world: what the temporal effects remember is of the last one - a camera held at the same place would
    // find it again; every history starts again, seeded in this frame - vulkan_rt_history.h)
    restart_temporal_state_locked(state);
}

// (added by the first frame) The sky model's table and the sun's light made for the frame's sun before any view is
// drawn (the sun's pass and the fog would make it later in the frame - after the one-bounce light has read the sun's
// colour): only while the sun's effects or the sky model are on.
void VulkanRayTracing::prepare_frame()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    const Scene& made = scene();
    const RtSunSettings& settings = sun_settings_held();
    // (added by the sky) rt_sky: a new level's sky matched before its first view, so what reads the drawn sky's colours
    // (the fog's table, made next) has the new one from the first frame
    if (made.installed && state.draws_made) {
        prepare_rt_sky(state);
    }
    if (!made.installed || !state.draws_made || !(settings.sun || settings.bloom || settings.sky_model)) {
        return;
    }
    std::array<float, 3> toward{};
    if (frame_sun(&toward)) {
        update_sky(state, outside_pass(state), toward);
    }
}

rt::ProbeResult VulkanRayTracing::probe(const rt::ProbeRequest& ray)
{
    std::vector<rt::ProbeResult> results;
    probe_many(std::span<const rt::ProbeRequest>(&ray, 1), &results);
    return results.empty() ? rt::ProbeResult{} : results.front();
}

// (the console's `rt probe`) The clouds' shadow map at the point (read back: the frame's work finished first) - its
// share of the light there (the map's transmittance over the lighting state's mean beam, as the shadows pass reads it,
// cloud_map_kept) - and the light the map was made for.
std::string VulkanRayTracing::describe_light(const std::array<float, 3>& point)
{
    // the light the shadows are cast from, and whether the world's and the objects' casters keep it from the point (a
    // ray each - the shadows pass's, from a little above the point)
    const rt::SceneSun sun = rt::scene_sun();
    const rt::DayLight day = rt::day_light();
    std::string out = text::format("light here: the shadows' light %s toward %.3f %.3f %.3f",
                                   sun.found() ? "found" : "none", static_cast<double>(std::get<0>(sun.toward)),
                                   static_cast<double>(std::get<1>(sun.toward)), static_cast<double>(std::get<2>(sun.toward)));
    if (sun.found()) {
        constexpr float kLift = 2.0F;
        const std::array<float, 3> from{std::get<0>(point), std::get<1>(point) + kLift, std::get<2>(point)};
        const std::array<rt::ProbeRequest, 2> rays{
            rt::ProbeRequest{.origin = from, .direction = sun.toward, .max_distance = 1.0e6F,
                             .cull_mask = kMaskWorld | kMaskAlphaTested, .cutouts = true},
            rt::ProbeRequest{.origin = from, .direction = sun.toward, .max_distance = 1.0e6F, .cull_mask = kMaskObjects}};
        std::vector<rt::ProbeResult> hits;
        probe_many(rays, &hits);
        if (hits.size() == rays.size()) {
            out += text::format(" - the world's casters %s it (%.0f units), the objects' %s it",
                                hits[0].hit ? "block" : "don't block", static_cast<double>(hits[0].distance),
                                hits[1].hit ? "block" : "don't block");
        }
    }
    out += text::format("; the lighting's cloud cover %.2f keeping %.3f of the direct light on average, %.3f of the "
                        "light on a level surface direct",
                        static_cast<double>(day.cloud_cover), static_cast<double>(day.cloud_beam),
                        static_cast<double>(rt::direct_share_now(day, sun.found(), 0.0)));
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    std::vector<float> texels;
    CloudShadowMap made{};
    if (!read_cloud_shadow_map(state, &texels, &made) || texels.empty()) {
        return out + "; no clouds' shadow map";
    }
    const auto side = static_cast<std::size_t>(std::lround(std::sqrt(static_cast<double>(texels.size()))));
    const float rise = std::max(core::at(made.light, 1), static_cast<float>(rt::kCloudMapLeastRise));
    const float up = std::max(core::at(made.place, 1) - std::get<1>(point), 0.0F) / rise;
    const float base_x = std::get<0>(point) + (core::at(made.light, 0) * up);
    const float base_z = std::get<2>(point) + (core::at(made.light, 2) * up);
    const float u = ((base_x - core::at(made.place, 0)) * core::at(made.place, 3)) + 0.5F;
    const float v = ((base_z - core::at(made.place, 2)) * core::at(made.place, 3)) + 0.5F;
    if (!(u >= 0.0F && u < 1.0F && v >= 0.0F && v < 1.0F) || side == 0) {
        return out + text::format("; the point is off the clouds' shadow map (%.2f, %.2f)", static_cast<double>(u),
                                  static_cast<double>(v));
    }
    const auto column = std::min(static_cast<std::size_t>(u * static_cast<float>(side)), side - 1);
    const auto row = std::min(static_cast<std::size_t>(v * static_cast<float>(side)), side - 1);
    const float kept = core::at(texels, (row * side) + column);
    const float share = core::at(made.light, 3);
    out += text::format("; the clouds' map toward %.3f %.3f %.3f keeps %.3f over that mean here (%.3f of the light), its "
                        "shadow kept %.2f",
                        static_cast<double>(core::at(made.light, 0)), static_cast<double>(core::at(made.light, 1)),
                        static_cast<double>(core::at(made.light, 2)), static_cast<double>(kept),
                        static_cast<double>(kept * std::max(day.cloud_beam, 1e-4F)), static_cast<double>(share));
    return out;
}

// The probe's buffers: the rays packed into an upload buffer, the hits' read-back buffer (false: none made).
bool make_probe_buffers(Backend& state, std::span<const TracedRay> rays, DeviceBuffer* ray_buffer, DeviceBuffer* hit_buffer)
{
    const VkDeviceSize ray_bytes = rays.size() * sizeof(PackedRay);
    const VkDeviceSize hit_bytes = rays.size() * sizeof(PackedHit);
    if (!state.memory.create_buffer(ray_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferPlace::kUpload, ray_buffer) ||
        !state.memory.create_buffer(hit_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferPlace::kReadBack,
                                    hit_buffer) ||
        ray_buffer->mapped == nullptr || hit_buffer->mapped == nullptr) {
        state.memory.destroy_buffer(ray_buffer);
        state.memory.destroy_buffer(hit_buffer);
        return false;
    }
    std::vector<PackedRay> packed(rays.size());
    for (std::size_t i = 0; i < rays.size(); ++i) {
        const TracedRay& ray = core::at(rays, i);
        core::at(packed, i) = {.origin_t_min = {std::get<0>(ray.origin), std::get<1>(ray.origin),
                                                std::get<2>(ray.origin), ray.t_min},
                               .direction_t_max = {std::get<0>(ray.direction), std::get<1>(ray.direction),
                                                   std::get<2>(ray.direction), ray.t_max},
                               .cull_mask = {ray.cull_mask, (ray.cutouts ? 1U : 0U) | (ray.albedo ? 2U : 0U), 0, 0}};
    }
    std::memcpy(ray_buffer->mapped, packed.data(), ray_bytes);
    state.memory.flush(*ray_buffer, 0, ray_bytes);
    return true;
}

// The probe's descriptor set pointed at `frame`'s TLAS and the buffers - only while no recorded dispatch that reads it
// is still to run (the frame's work finished first, or no probe_later in flight).
void write_probe_set(const Scene& made, const FrameScene& frame, const DeviceBuffer& ray_buffer,
                     const DeviceBuffer& hit_buffer)
{
    const VkDeviceSize ray_bytes = ray_buffer.bytes;
    const VkDeviceSize hit_bytes = hit_buffer.bytes;
    const VkWriteDescriptorSetAccelerationStructureKHR structure{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &frame.tlas.handle};
    const VkDescriptorBufferInfo ray_info{.buffer = ray_buffer.buffer, .offset = 0, .range = ray_bytes};
    const VkDescriptorBufferInfo hit_info{.buffer = hit_buffer.buffer, .offset = 0, .range = hit_bytes};
    const VkDescriptorBufferInfo geometry_info{.buffer = frame.geometry.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const std::array<VkWriteDescriptorSet, 4> writes{{
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .pNext = &structure,
         .dstSet = made.probe.set,
         .dstBinding = 0,
         .dstArrayElement = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
         .pImageInfo = nullptr,
         .pBufferInfo = nullptr,
         .pTexelBufferView = nullptr},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .pNext = nullptr,
         .dstSet = made.probe.set,
         .dstBinding = 1,
         .dstArrayElement = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pImageInfo = nullptr,
         .pBufferInfo = &ray_info,
         .pTexelBufferView = nullptr},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .pNext = nullptr,
         .dstSet = made.probe.set,
         .dstBinding = 2,
         .dstArrayElement = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pImageInfo = nullptr,
         .pBufferInfo = &hit_info,
         .pTexelBufferView = nullptr},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .pNext = nullptr,
         .dstSet = made.probe.set,
         .dstBinding = 3,
         .dstArrayElement = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pImageInfo = nullptr,
         .pBufferInfo = &geometry_info,
         .pTexelBufferView = nullptr},
    }};
    vkUpdateDescriptorSets(made.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

// The probe's dispatch of `count` rays recorded (its set written first): after the host's writes and the TLAS's build
// (recorded before it - in the frame's stream, for probe_later), its hits made visible to the host.
void record_probe(Backend& state, const Scene& made, VkCommandBuffer commands, uint32_t count)
{
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    barrier(commands, VK_PIPELINE_STAGE_HOST_BIT | kBuildStage,
            VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, made.probe.pipeline);
    const std::array<VkDescriptorSet, 2> sets{made.probe.set, material_set};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, made.probe.pipeline_layout, 0,
                            static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);
    vkCmdPushConstants(commands, made.probe.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(count),
                       &count);
    vkCmdDispatch(commands, (count + kProbeGroup - 1) / kProbeGroup, 1, 1);
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
}

// The hits read back from the probe's buffer.
void read_hits(Backend& state, const DeviceBuffer& hit_buffer, std::size_t count, std::vector<TracedHit>* hits)
{
    vmaInvalidateAllocation(state.memory.allocator(), hit_buffer.allocation, 0, VK_WHOLE_SIZE);
    std::vector<PackedHit> packed(count);
    std::memcpy(packed.data(), hit_buffer.mapped, count * sizeof(PackedHit));
    hits->clear();
    hits->reserve(packed.size());
    for (const PackedHit& each : packed) {
        hits->push_back({.hit = (each.flags & kProbeHitFlag) != 0,
                         .t = each.t,
                         .instance = each.instance,
                         .custom_index = each.custom_index,
                         .primitive = each.primitive,
                         .barycentrics = each.barycentrics,
                         .front_face = (each.flags & kProbeFrontFlag) != 0,
                         .seen_through = each.seen_through,
                         .albedo = {std::get<0>(each.albedo), std::get<1>(each.albedo), std::get<2>(each.albedo)}});
    }
}

// A probe's request as the pass's ray (its direction made a unit one: distances in the request's units).
TracedRay traced_of(const rt::ProbeRequest& ray)
{
    const std::array<float, 3>& way = ray.direction;
    const float length = std::sqrt((std::get<0>(way) * std::get<0>(way)) + (std::get<1>(way) * std::get<1>(way)) +
                                   (std::get<2>(way) * std::get<2>(way)));
    // (a ray of no length: traced to nothing - t_max 0)
    const float scale = length > 0.0F ? 1.0F / length : 0.0F;
    return {.origin = ray.origin,
            .direction = {std::get<0>(way) * scale, std::get<1>(way) * scale,
                          length > 0.0F ? std::get<2>(way) * scale : 1.0F},
            .t_min = 0.0F,
            .t_max = length > 0.0F ? ray.max_distance : 0.0F,
            .cull_mask = ray.cull_mask & rt::kAllMasks,
            .cutouts = ray.cutouts,
            .albedo = ray.albedo};
}

// A hit as the probe's answer (`meshes`: the traced TLAS's instances' meshes).
rt::ProbeResult result_of(const TracedHit& hit, std::span<const rt::MeshId> meshes)
{
    rt::ProbeResult result;
    result.traced = true;
    result.hit = hit.hit;
    result.seen_through = hit.seen_through;
    if (hit.hit) {
        result.albedo = hit.albedo;
        result.distance = hit.t;
        result.instance = hit.instance;
        result.material = hit.custom_index;
        result.primitive = hit.primitive;
        if (hit.instance < meshes.size()) {
            result.mesh = core::at(meshes, hit.instance);
        }
    }
    return result;
}

void VulkanRayTracing::probe_many(std::span<const rt::ProbeRequest> rays, std::vector<rt::ProbeResult>* results)
{
    constexpr std::size_t kBatch = std::size_t{1} << 20; // rays a dispatch (its buffers: about 80 MB)
    results->assign(rays.size(), rt::ProbeResult{});
    std::vector<TracedRay> traced;
    std::vector<TracedHit> hits;
    for (std::size_t first = 0; first < rays.size(); first += kBatch) {
        const std::size_t count = std::min(kBatch, rays.size() - first);
        traced.assign(count, TracedRay{});
        for (std::size_t i = 0; i < count; ++i) {
            core::at(traced, i) = traced_of(core::at(rays, first + i));
        }
        if (trace_rays_now(traced, &hits) != TraceResult::kTraced || hits.size() != count) {
            return;
        }
        const std::scoped_lock lock(backend().mutex);
        const FrameScene& frame = core::at(scene().frames, scene().current);
        for (std::size_t i = 0; i < count; ++i) {
            core::at(*results, first + i) = result_of(core::at(hits, i), frame.meshes);
        }
    }
}

// (added for the relit mode's moving light) The rays recorded into the frame's stream after its TLAS's build - no wait:
// answered by probe_ready once the device has done the frame.
uint64_t VulkanRayTracing::probe_later(std::span<const rt::ProbeRequest> rays)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    constexpr std::size_t kMostRays = std::size_t{1} << 20; // (probe_many's batch)
    if (!made.installed || !made.any_built || !state.draws_made || rays.empty() || rays.size() > kMostRays ||
        !made.later.empty()) {
        return 0;
    }
    const FrameScene& frame = core::at(made.frames, made.current);
    if (!frame.built || !make_probe_pass(made, state)) {
        return 0;
    }
    std::vector<TracedRay> traced(rays.size());
    for (std::size_t i = 0; i < rays.size(); ++i) {
        core::at(traced, i) = traced_of(core::at(rays, i));
    }
    DeviceBuffer ray_buffer;
    LaterProbe probe{.ticket = made.next_ticket++, .serial = 0, .hits = {}, .count = rays.size(), .meshes = frame.meshes};
    if (!make_probe_buffers(state, traced, &ray_buffer, &probe.hits)) {
        return 0;
    }
    write_probe_set(made, frame, ray_buffer, probe.hits);
    record_probe(state, made, outside_pass(state), static_cast<uint32_t>(rays.size()));
    probe.serial = state.frames.serial();
    state.frames.retire(ray_buffer); // (destroyed once the frame is done)
    const uint64_t ticket = probe.ticket;
    made.later.push_back(std::move(probe));
    return ticket;
}

bool VulkanRayTracing::probe_ready(uint64_t ticket, std::vector<rt::ProbeResult>* results)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    results->clear();
    const auto found =
        std::ranges::find_if(made.later, [ticket](const LaterProbe& each) { return each.ticket == ticket; });
    if (found == made.later.end()) {
        return true; // (lost: the scene released)
    }
    if (state.frames.completed() < found->serial) {
        return false;
    }
    std::vector<TracedHit> hits;
    read_hits(state, found->hits, found->count, &hits);
    results->reserve(hits.size());
    for (const TracedHit& hit : hits) {
        results->push_back(result_of(hit, found->meshes));
    }
    state.memory.destroy_buffer(&found->hits);
    made.later.erase(found);
    return true;
}

void VulkanRayTracing::probe_forget(uint64_t ticket)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    const auto found =
        std::ranges::find_if(made.later, [ticket](const LaterProbe& each) { return each.ticket == ticket; });
    if (found != made.later.end()) {
        state.frames.retire(found->hits); // (its dispatch may be still to run: destroyed once this frame is done)
        made.later.erase(found);
    }
}

} // namespace

SceneView current_scene(const Backend& state)
{
    (void)state;
    const Scene& made = scene();
    if (!made.installed || !made.any_built) {
        return {};
    }
    const FrameScene& frame = core::at(made.frames, made.current);
    return {.tlas = frame.tlas.handle,
            .address = frame.tlas.address,
            .instances = frame.count,
            .frame = frame.frame,
            .geometry = frame.geometry.buffer,
            .geometry_bytes = geometry_table_bytes(frame.count),
            .reflective_instances = frame.reflective,
            .instances_address = frame.instances_address,
            .live_key = frame.live_key,
            .light_key = frame.light_key};
}

void scene_instance_triangles(const Backend& state, std::vector<uint32_t>* out)
{
    (void)state;
    out->clear();
    const Scene& made = scene();
    if (!made.installed || !made.any_built) {
        return;
    }
    const FrameScene& frame = core::at(made.frames, made.current);
    out->reserve(frame.meshes.size());
    for (const rt::MeshId id : frame.meshes) {
        const auto found = made.meshes.find(id);
        out->push_back(found != made.meshes.end() && found->second.built ? found->second.triangles : 0U);
    }
}

std::string_view scene_geometry_glsl()
{
    // (round L) the light store's decode (engine/gfx/light_store.h) after the extensions and the bindings' defines
    static const std::string made = [] {
        const std::size_t at = kGeometryGlsl.find("struct GeometryRecord {");
        return std::string(kGeometryGlsl.substr(0, at)) + rt::kLightStoreGlsl + std::string(kGeometryGlsl.substr(at));
    }();
    return made;
}

// (round MIST - one water surface for every ray; moved here from the path tracer, round WAVES) The water's surface where
// a ray meets it - the raster water's (water_shader.h water_waves_glsl). Every ray pass reads it the same way: the waves
// from the instance's row (GEOMETRY_WATER: the body its last draw was handed, with the waves' clock and the rain's cell),
// the ripple texture from the material table's slot kept for it. Before, only the path tracer bound the ripples and the
// clock, so a shadow ray crossed the flat mesh - its share through the water at a grazing sun the plane's Fresnel.
constexpr const char* kWaterSurfaceGlsl = R"(
vec4 water_surface_part(uvec2 address, uint part)
{
    uint at = part * 16u;
    return vec4(uintBitsToFloat(geometry_word(address, at)), uintBitsToFloat(geometry_word(address, at + 4u)),
                uintBitsToFloat(geometry_word(address, at + 8u)), uintBitsToFloat(geometry_word(address, at + 12u)));
}
// The waves' normal (world, facing up) where a ray meets water at world point x: its body's swell and ripples - and the
// rain's rings - as the water shader takes them, at full detail (no fade by a footprint: a pixel's many rays resolve what
// a fragment's derivatives average). False: no waves known (a body not measured, an object's mesh - the water shader
// draws those still): the flat surface.
bool water_surface_normal(uint instance, vec3 x, out vec3 n)
{
    n = vec3(0.0, 1.0, 0.0);
    GeometryRecord g = geometry_record(instance);
    if ((g.flags & GEOMETRY_LIVE) == 0u || (g.flags & GEOMETRY_WATER) == 0u) {
        return false;
    }
    // (the vec4s read one by one: a local array of them takes the buffer's array stride - invalid SPIR-V)
    vec4 slopes = water_surface_part(g.water_address, 0u);
    vec4 speeds = water_surface_part(g.water_address, 1u);
    vec4 sea_part = water_surface_part(g.water_address, 2u);
    vec4 last = water_surface_part(g.water_address, 3u);  // the wind's way, the rain's share
    vec4 clock = water_surface_part(g.water_address, 4u); // the waves' clock, the ripples there, the rain's cell
    WaterSea sea = WaterSea(slopes, speeds, sea_part, last.xy);
    float t = clock.x;
    vec3 swell = water_swell(sea, x.xz, t, 0.0);
    vec3 ripple = vec3(0.0);
    if (clock.y > 0.5) {
        vec2 a;
        vec2 b;
        water_ripple_places(sea, x.xz, t, a, b);
        ripple = water_ripples_of(
            sea,
            textureLod(sampler2D(material_textures[WATER_RIPPLES_SLOT], material_samplers[WATER_RIPPLES_SAMPLER]), a, 0.0),
            textureLod(sampler2D(material_textures[WATER_RIPPLES_SLOT], material_samplers[WATER_RIPPLES_SAMPLER]), b, 0.0));
    }
    if (clock.z > 0.0) {
        ripple.xy += rain_ripple(x.xz, vec4(clock.z, RAIN_RIPPLE_LAYERS, t, RAIN_RIPPLE_LIFE)) * last.z;
    }
    n = water_wave_normal(swell, ripple.xy);
    return true;
}
// The normal a ray crossing water's surface at a hit (the mesh's normal `normal`, travelling along `dir`) meets, facing the
// ray: the waves' where the surface faces up (the water shader's rule: smoothstep(0.82, 0.94) of its facing - a
// waterfall's sheet stays flat), seen from below their underside; a facet turned away from the ray (the far side of a
// wave, hidden behind its crest) the plane's.
vec3 water_surface_facet(uint instance, vec3 position, vec3 normal, vec3 dir)
{
    vec3 face = dot(normal, dir) < 0.0 ? normal : -normal;
    vec3 up;
    if (!water_surface_normal(instance, position, up)) {
        return face;
    }
    float upward = smoothstep(0.82, 0.94, abs(normal.y));
    vec3 n = normalize(mix(face, face.y >= 0.0 ? up : -up, upward));
    return dot(n, dir) < 0.0 ? n : face;
}
)";

std::string_view cutout_rays_glsl()
{
    // (round PT-B) the glass's F0 (the material table's) and the display's gamma (rt_display.h - a filter's colour
    // decoded to linear light, as the display transfer's linear_from_display) written in as constants
    static const std::string made = [] {
        std::string text = "const float HIT_GLASS_F0 = " +
                           std::to_string(std::get<0>(rt::material_f0(rt::MaterialKind::kGlass))) +
                           ";\nconst float HIT_WATER_F0 = " +
                           std::to_string(std::get<0>(rt::material_f0(rt::MaterialKind::kWater))) +
                           ";\nconst float HIT_BLEND_GAMMA = " + std::to_string(rt::kDisplayGamma) +
                           ";\nconst float RAY_LAYER_LIFT = " + std::to_string(kLayerLift) + ";\n"; // (round DECAL)
        text += rt::kCoverageGlsl; // (round SKIN: the prepass's threshold for a blended surface - coverage_least)
        // (round MIST - one water surface for every ray) the water shader's waves and the rain's rings, then the water's
        // surface where a ray meets it (water_surface_facet)
        text += water_waves_glsl();
        text += rain::glsl_constants();
        text += rain::ripple_glsl();
        text += "const uint WATER_RIPPLES_SLOT = " + std::to_string(kWaterRipplesSlot) +
                "u;\nconst uint WATER_RIPPLES_SAMPLER = " + std::to_string(kMaterialLinearWrapSampler) + "u;\n";
        text += kWaterSurfaceGlsl;
        text += R"(
// (round PF - the path tracer's cost) What the tests of a candidate hit read, read once each: a ray's candidates on
// cut-out and seen-through surfaces are most of the device's time in the light rays (every pass's ray_light), and each
// read the triangle's record, all three corners (positions, UVs, colours), the material record and the texel twice
// (hit_vertices, hit_uv_set, material_texel_lod, material_drawn_alpha). These give the same values from the corners'
// UVs and alphas alone and one texel - the same arithmetic in the same order as hit_uv / hit_uv_set, hit_colour and
// material_drawn_alpha / material_alpha_passes.
vec2 corners_uv(GeometryRecord g, uvec3 corners, vec2 barycentrics, uint offset)
{
    if ((g.flags & GEOMETRY_UV) == 0u) {
        return vec2(0.0);
    }
    float weights[3] = float[3](1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    vec2 uv = vec2(0.0);
    for (uint k = 0u; k < 3u; ++k) {
        uv += vec2(geometry_float(g, corners[k], offset), geometry_float(g, corners[k], offset + 4u)) * weights[k];
    }
    return uv;
}
float corners_alpha(GeometryRecord g, uvec3 corners, vec2 barycentrics)
{
    vec3 a = vec3(1.0);
    if ((g.flags & GEOMETRY_COLOUR) != 0u) {
        uvec3 at = g.vertex_offset + corners * g.stride + g.colour_offset;
        a = vec3(float(geometry_word(g.vertex_address, at.x) >> 24), float(geometry_word(g.vertex_address, at.y) >> 24),
                 float(geometry_word(g.vertex_address, at.z) >> 24)) / 255.0;
    }
    return a.x * (1.0 - barycentrics.x - barycentrics.y) + a.y * barycentrics.x + a.z * barycentrics.y;
}
// The texel of a material's texture (material_texel_lod at level 0) and the alpha the game draws there with the vertex
// alpha (material_drawn_alpha).
float record_drawn_alpha(GeometryRecord g, uvec3 corners, Material m, vec2 uv, vec2 barycentrics, out vec4 texel)
{
    uint slot = m.texture_slot;
    uint chosen = min(m.sampler_index, 31u);
    texel = textureLod(sampler2D(material_textures[nonuniformEXT(slot)], material_samplers[nonuniformEXT(chosen)]), uv,
                       0.0);
    float a = texel.a;
    if ((m.flags & MATERIAL_TEXTURE_ALPHA) == 0u) {
        a = clamp(2.0 * corners_alpha(g, corners, barycentrics) * a, 0.0, 1.0);
    }
    return a;
}
// material_alpha_passes with the record in hand.
bool record_alpha_passes(Material m, float alpha)
{
    if ((m.flags & MATERIAL_ALPHA_TESTED) == 0u) {
        return true;
    }
    return uint(round(clamp(alpha, 0.0, 1.0) * 255.0)) >= uint(round(clamp(m.alpha_ref, 0.0, 1.0) * 255.0));
}

bool cutout_kept(uint instance, uint primitive, uint id, vec2 barycentrics)
{
    GeometryRecord g = geometry_record(instance);
    uvec3 corners;
    if (!geometry_triangle(g, primitive, corners)) {
        return true;
    }
    // (path tracing, stage 3: the alpha the game tests - the vertex alpha with the texel's, not the pass's fixed alpha;
    // the UVs of the first set, as hit_uv)
    Material m = material(id);
    if ((m.flags & MATERIAL_ALPHA_TESTED) == 0u) {
        return true; // (no test: nothing to read)
    }
    vec4 texel;
    return record_alpha_passes(m, record_drawn_alpha(g, corners, m, corners_uv(g, corners, barycentrics, g.uv_offset),
                                                     barycentrics, texel));
}

// (round PERF6) A pass's own count of the candidates its rays meet (0 a camera ray's - trace_drawn -, 1 a seen-through
// test's, 2 a blocking test's); nothing unless the pass defines it (vulkan_restir_di.cpp's frame counts)
#ifndef RAY_CANDIDATE_SEEN
#define RAY_CANDIDATE_SEEN(kind)
#endif
// (round NOBIAS3 - defined below) whether a candidate is a blended layer lying on the surface the ray leaves
// (ray_light_leaving's face): the world's seen-through instances only
bool layer_of_origin(uint instance, uint primitive, mat4x3 to_world, vec3 dir, float t);
// (round GLAZING) A light file's seal (rt::kLightOnly - vulkan_rt_scene.h kMaskLightOnly): every light ray that asks for the
// world's surfaces (0x01 / 0x04) meets it - a light-only blocker; a camera ray or a reflection never asks for it. A
// visibility from the eye (an emitter's splat seen by the camera) adds RAY_EYE_SIGHT (above the masks' 8 bits): no seal.
const uint RAY_LIGHT_ONLY = 0x10u;
const uint RAY_EYE_SIGHT = 0x200u;
bool ray_blocked(uint mask, vec3 origin, vec3 direction, float reach)
{
    if (mask == 0u || reach <= 0.0) {
        return false;
    }
    if ((mask & RAY_EYE_SIGHT) != 0u) {
        mask &= 0xFFu;
    } else if ((mask & 0x05u) != 0u) {
        mask |= RAY_LIGHT_ONLY;
    }
    // (round NOBIAS3) A cut-out blended layer (a blended material that also alpha-tests: render_pc's cut-out blended
    // materials cast - shape_of) lying on the ray's own surface is that surface's material layer, as the camera's rays
    // take it (trace_drawn) and seen_through lets it pass: not a cover between the surface and its light. Before, only
    // seen_through let such a layer pass; here it blocked - New Orleans' painted road lines (a mesh 0.25 units over the
    // asphalt, blended and alpha-tested) cut every lamp's light off the asphalt under them: the lines never lit in ReSTIR
    // DI while the reference (its rays start on the paint) lit them brightly. At most twice more past such a layer an
    // opacity micromap committed (what lies behind it still counts).
    float from = 0.0;
    for (uint part = 0u; part < 3u; ++part) {
        rayQueryEXT query;
        rayQueryInitializeEXT(query, u_scene, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin, from, direction, reach);
        while (rayQueryProceedEXT(query)) {
            RAY_CANDIDATE_SEEN(2u);
            if (rayQueryGetIntersectionTypeEXT(query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) {
                continue;
            }
            uint i = rayQueryGetIntersectionInstanceIdEXT(query, false);
            uint p = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
            if (cutout_kept(i, p, rayQueryGetIntersectionInstanceCustomIndexEXT(query, false),
                            rayQueryGetIntersectionBarycentricsEXT(query, false)) &&
                !layer_of_origin(i, p, rayQueryGetIntersectionObjectToWorldEXT(query, false), direction,
                                 rayQueryGetIntersectionTEXT(query, false))) {
                rayQueryConfirmIntersectionEXT(query);
            }
        }
        if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            return false;
        }
        float committed = rayQueryGetIntersectionTEXT(query, true);
        if (!layer_of_origin(rayQueryGetIntersectionInstanceIdEXT(query, true),
                             rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                             rayQueryGetIntersectionObjectToWorldEXT(query, true), direction, committed)) {
            return true;
        }
        from = committed * 1.0001 + 1.0e-3;
        if (from >= reach) {
            return false;
        }
    }
    return false;
}
// (path tracing, stage 3 - P2: the blended surfaces traced) How a ray meets a surface, from its material's first pass
// as the game draws it (its blend mode, alpha and class) - never from what the object is:
const uint HIT_SOLID = 0u;    // not blended: a surface wherever its alpha test passes (cutout_kept)
const uint HIT_COVERAGE = 1u; // blended over what is behind by an alpha (blend modes 5 / 6, and a blended pass that
                              // replaces it - 0, 11 - 13): a surface over `coverage` of it, seen through the rest
const uint HIT_GLASS = 2u;    // seen through, of the glass class: `coverage` its painted part, the rest a thin pane of
                              // glass - Fresnel reflection (HIT_GLASS_F0), the rest straight through
const uint HIT_FILTER = 3u;   // multiplies what is behind (7 / 8 by an alpha, 15 by its colour): no surface; the light
                              // through it x `tint`
const uint HIT_ADDED = 4u;    // adds to or takes from what is behind (1 - 4, 9, 10: glows, light cards, grime): no
                              // surface; light passes unchanged, its own emission (the light store's) added
const uint HIT_INSTANCE_TRANSPARENT = 64u; // (rt::kTransparent)
const uint HIT_CLASS_GLASS = 2u;              // (rt::kReflectGlass)
const uint HIT_CLASS_WATER = 1u;              // (rt::kReflectWater)
// (round LW) `f0`: a seen-through dielectric's Fresnel reflectance face-on - glass's, or water's (the game's water, met as a
// thin interface the same way: its texture's coverage the water's own colour, the rest reflected by Fresnel or seen
// through); `water` - the path tracer reflects water's whole surface by Fresnel first (water_shader.cpp's model)
struct HitBlend {
    uint kind;
    float coverage;
    vec3 tint;
    float f0;
    bool water;
};
HitBlend hit_blend(uint instance, uint primitive, uint id, vec2 barycentrics)
{
    HitBlend b;
    b.kind = HIT_SOLID;
    b.coverage = 1.0;
    b.tint = vec3(1.0);
    b.f0 = HIT_GLASS_F0;
    b.water = false;
    GeometryRecord g = geometry_record(instance);
    if ((g.instance_flags & HIT_INSTANCE_TRANSPARENT) == 0u) {
        return b;
    }
    uvec3 corners;
    if (!geometry_triangle(g, primitive, corners)) {
        return b;
    }
    Material m = material(id);
    uint mode = m.blend & 0xFFFFFFu;
    if (mode == 1u || mode == 2u || mode == 3u || mode == 4u || mode == 9u || mode == 10u) {
        b.kind = HIT_ADDED;
        b.coverage = 0.0;
        return b;
    }
    if (mode == 8u) { // (round PF: the pass's fixed alpha alone - no texel read)
        b.kind = HIT_FILTER;
        b.coverage = 0.0;
        b.tint = vec3(clamp(m.colour.a, 0.0, 1.0));
        return b;
    }
    uint kind = m.reflection_class == HIT_CLASS_GLASS || m.reflection_class == HIT_CLASS_WATER ? HIT_GLASS : HIT_COVERAGE;
    b.water = m.reflection_class == HIT_CLASS_WATER;
    b.f0 = b.water ? HIT_WATER_F0 : HIT_GLASS_F0;
    // (round PF: one texel, the corners' UVs of the material's set and their alphas - corners_uv, record_drawn_alpha)
    vec4 texel;
    uint uv_offset = g.uv_offset + (m.uv_set < ((g.flags >> 8) & 15u) ? m.uv_set * 8u : 0u);
    float a = record_drawn_alpha(g, corners, m, corners_uv(g, corners, barycentrics, uv_offset), barycentrics,
                                 texel); // (the pass's alpha as the game draws it)
    bool kept = record_alpha_passes(m, a);
    if (mode == 7u || mode == 15u) {
        b.kind = HIT_FILTER;
        b.coverage = 0.0;
        if (mode == 7u) {
            b.tint = vec3(kept ? a : 1.0);
        } else {
            b.tint = kept ? clamp(pow(clamp(texel.rgb * m.colour.rgb, 0.0, 1.0), vec3(HIT_BLEND_GAMMA)), 0.0, 1.0) : vec3(1.0);
        }
        return b;
    }
    float covered = mode == 5u ? a : (mode == 6u ? clamp(m.colour.a, 0.0, 1.0) : 1.0);
    b.coverage = kept ? covered : 0.0;
    b.kind = kind;
    return b;
}
// The share of light a thin dielectric interface reflects at `cos_theta` (Schlick): glass's (HIT_GLASS_F0), or `f0`'s.
float hit_dielectric_reflectance(float cos_theta, float f0)
{
    float c = clamp(1.0 - abs(cos_theta), 0.0, 1.0);
    float c2 = c * c;
    return f0 + (1.0 - f0) * c2 * c2 * c;
}
float hit_glass_reflectance(float cos_theta) { return hit_dielectric_reflectance(cos_theta, HIT_GLASS_F0); }
// The light a ray takes through a blended surface it crosses (shadow rays: its expected share - a covered part blocks
// it, glass reflects some of it, a filter tints it, an added surface lets it all through).
vec3 hit_blend_transmittance(HitBlend b, float cos_theta)
{
    if (b.kind == HIT_ADDED) {
        return vec3(1.0);
    }
    if (b.kind == HIT_FILTER) {
        return b.tint;
    }
    float open = 1.0 - b.coverage;
    if (b.kind == HIT_GLASS) {
        open *= 1.0 - hit_dielectric_reflectance(cos_theta, b.f0);
    }
    return vec3(open);
}

// (round CW) The surface the per-surface lighting's prepass keeps at a pixel (vulkan_surface_light.h, step 1): an opaque or
// cut-out one where its alpha test passes, a blended one (HIT_COVERAGE / HIT_GLASS - an alpha blend) where its coverage is
// above the prepass's threshold at the pixel (ray_drawn_least - its kLightDepthHalf: (round RR2) above a half, the
// surface is the pixel's; round SKIN's stochastic coverage only under the comparison switch); never a filter or an added
// one (no depth of theirs is kept). The
// light inputs are made for that surface, so a pass that finds the pixel's surface by a camera ray takes this test and
// every drawn instance (RAY_DRAWN: the seen-through ones too). With the opaque kinds alone, a blended layer the prepass
// kept - a road's painted crosswalk, 0.8 units over the asphalt - was missed: the ray found the asphalt under it, and the
// light rays from there were shaded by the paint over it, texel by texel as its alpha (dark blotches over the paint).
const uint RAY_DRAWN = 0x87u; // (kMaskWorld, kMaskObjects, kMaskAlphaTested, kMaskNoShadow - not kMaskAddsLight)
// (round U2) depth_triangle for layer 1 (a flag above the instance masks' 8 bits, with RAY_DRAWN's kinds): only what the
// see-through draws' depth holds - a seen-through instance, or water (its material's class: the classification's rule,
// water_drawn_at - a pool drawn without a see-through class is still water). A shallow pool's bed lies within the depth's
// match of its water: the nearest triangle alone took the bed for the water - its material, its specular.
const uint RAY_LAYER_ONE = RAY_DRAWN | 0x100u;
const uint RAY_INSTANCE_APART = 512u; // (round PG: rt::kDrawnApart - drawn by a pass of its own, never the prepass's)
const uint RAY_INSTANCE_OBJECT = 32u; // (rt::kObject)
// (round DECAL) a layer lies on a surface facing as it does: |cos| between the two faces at least this (~25 degrees)
const float RAY_LAYER_FACING = 0.9;
// (round SKIN - engine/gfx/rt_coverage.h) the least coverage of a blended surface the prepass kept at the pixel a camera
// ray is traced for: the raster's threshold there (coverage_least - (round RR2) a half; under the comparison switch its
// pixel and the frame's seed), set by the pass before its camera_surface
float ray_drawn_least = 0.5 - 1.0e-6;
// (round NEARRAY) where along a camera ray trace_drawn_layered starts looking (0: the eye). A caller that knows how far the
// prepass's surface is and drops a hit that isn't there needs nothing the ray meets well before it: the raster kept no such
// surface at the pixel - a cut-out's texel edge, a pane, a surface it doesn't draw. drawn_near leaves room for a layer lying
// on the surface met at a grazing angle (layer_gap is along the normal, the ray's way to it many times that).
float ray_drawn_from = 0.0;
float drawn_near(float expected) { return max(0.9 * expected - 16.0, 0.0); }
bool drawn_kept(uint instance, uint primitive, uint id, vec2 barycentrics)
{
    uint flags = geometry_record(instance).instance_flags;
    if ((flags & RAY_INSTANCE_APART) != 0u) {
        return false; // (round PG: a seen-through particle - the prepass never kept its pixels)
    }
    if ((flags & HIT_INSTANCE_TRANSPARENT) == 0u) {
        return cutout_kept(instance, primitive, id, barycentrics);
    }
    HitBlend b = hit_blend(instance, primitive, id, barycentrics);
    return (b.kind == HIT_COVERAGE || b.kind == HIT_GLASS) && b.coverage > ray_drawn_least;
}
// (round DECAL) How far a blended surface met at `t` along `dir` lies from `t_behind` along the blended triangle's own
// normal (its world face from its corners) - a layer on the surface behind it within RAY_LAYER_LIFT (ff_key.h kLayerLift:
// the raster's layer test, the same thickness); a huge value when its corners can't be read.
float layer_gap(uint instance, uint primitive, mat4x3 to_world, vec3 dir, float t, float t_behind)
{
    HitVertices v;
    if (!hit_vertices(instance, primitive, v)) {
        return 1.0e30;
    }
    vec3 n = cross(to_world * vec4(v.position[1] - v.position[0], 0.0), to_world * vec4(v.position[2] - v.position[0], 0.0));
    float l = length(n);
    return l > 0.0 ? abs(t_behind - t) * abs(dot(n / l, dir)) : 1.0e30;
}
// The nearest surface the prepass keeps along a camera ray (drawn_kept) before `reach`; false: none. (Round DECAL) A
// blended surface the test keeps that lies on the solid surface behind it (layer_gap within RAY_LAYER_LIFT) is that
// surface's material layer - the raster lays it there (vulkan_surface_light.h, the game's overlays: no depth of theirs
// kept) - unless the pixel's depth (`expected`, the distance the prepass's depth gives; negative: none known) is its own:
// a blended layer that writes depth (a road's painted crosswalk) the prepass kept.
// (round BAKEALB - one layer set) ... and the blended world layer lying on the surface it found (`layered`: its hit) -
// the overlay the raster lays into the surface's material (the DBuffer's layer, round DECAL)
bool trace_drawn_layered(vec3 origin, vec3 dir, float reach, float expected, out uint instance, out uint primitive,
                         out uint id, out vec2 barycentrics, out float t, out mat4x3 to_world, out bool layered,
                         out uint layer_instance, out uint layer_primitive, out uint layer_id, out vec2 layer_barycentrics,
                         out mat4x3 layer_world)
{
    layered = false;
    layer_instance = 0u;
    layer_primitive = 0u;
    layer_id = 0u;
    layer_barycentrics = vec2(0.0);
    layer_world = mat4x3(1.0);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoneEXT, RAY_DRAWN, origin, ray_drawn_from, dir, reach);
    bool blended = false; // (the nearest blended candidate the test keeps)
    float blended_t = reach;
    uint blended_instance = 0u;
    uint blended_primitive = 0u;
    uint blended_id = 0u;
    vec2 blended_bary = vec2(0.0);
    mat4x3 blended_world = mat4x3(1.0);
    while (rayQueryProceedEXT(query)) {
        RAY_CANDIDATE_SEEN(0u);
        if (rayQueryGetIntersectionTypeEXT(query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) {
            continue;
        }
        uint i = rayQueryGetIntersectionInstanceIdEXT(query, false);
        uint p = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
        uint m = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
        vec2 bc = rayQueryGetIntersectionBarycentricsEXT(query, false);
        if (!drawn_kept(i, p, m, bc)) {
            continue;
        }
        if ((geometry_record(i).instance_flags & HIT_INSTANCE_TRANSPARENT) == 0u) {
            rayQueryConfirmIntersectionEXT(query);
            continue;
        }
        float candidate_t = rayQueryGetIntersectionTEXT(query, false);
        if (candidate_t < blended_t) {
            blended = true;
            blended_t = candidate_t;
            blended_instance = i;
            blended_primitive = p;
            blended_id = m;
            blended_bary = bc;
            blended_world = rayQueryGetIntersectionObjectToWorldEXT(query, false);
        }
    }
    instance = 0u;
    primitive = 0u;
    id = 0u;
    barycentrics = vec2(0.0);
    t = reach;
    to_world = mat4x3(1.0);
    bool solid = rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT;
    float solid_t = solid ? rayQueryGetIntersectionTEXT(query, true) : reach;
    if (blended && blended_t < solid_t) {
        bool own_depth = expected >= 0.0 && abs(blended_t - expected) < abs(solid_t - expected);
        bool layer = solid && !own_depth && (geometry_record(blended_instance).instance_flags & RAY_INSTANCE_OBJECT) == 0u &&
                     layer_gap(blended_instance, blended_primitive, blended_world, dir, blended_t, solid_t) <= RAY_LAYER_LIFT;
        if (layer) {
            // (lying on it: facing as the solid surface does - a card standing across it is a surface of its own)
            HitVertices a;
            HitVertices b;
            mat4x3 solid_world = rayQueryGetIntersectionObjectToWorldEXT(query, true);
            layer = hit_vertices(blended_instance, blended_primitive, a) &&
                    hit_vertices(rayQueryGetIntersectionInstanceIdEXT(query, true),
                                 rayQueryGetIntersectionPrimitiveIndexEXT(query, true), b);
            if (layer) {
                vec3 na = cross(blended_world * vec4(a.position[1] - a.position[0], 0.0),
                                blended_world * vec4(a.position[2] - a.position[0], 0.0));
                vec3 nb = cross(solid_world * vec4(b.position[1] - b.position[0], 0.0),
                                solid_world * vec4(b.position[2] - b.position[0], 0.0));
                float la = length(na);
                float lb = length(nb);
                layer = la > 0.0 && lb > 0.0 && abs(dot(na / la, nb / lb)) >= RAY_LAYER_FACING;
            }
        }
        if (!layer) {
            instance = blended_instance;
            primitive = blended_primitive;
            id = blended_id;
            barycentrics = blended_bary;
            t = blended_t;
            to_world = blended_world;
            return true;
        }
        layered = true;
        layer_instance = blended_instance;
        layer_primitive = blended_primitive;
        layer_id = blended_id;
        layer_barycentrics = blended_bary;
        layer_world = blended_world;
    }
    if (!solid) {
        return false;
    }
    instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
    primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
    id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
    barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, true);
    t = solid_t;
    to_world = rayQueryGetIntersectionObjectToWorldEXT(query, true);
    return true;
}
bool trace_drawn(vec3 origin, vec3 dir, float reach, float expected, out uint instance, out uint primitive, out uint id,
                 out vec2 barycentrics, out float t, out mat4x3 to_world)
{
    bool layered;
    uint li;
    uint lp;
    uint lid;
    vec2 lb;
    mat4x3 lw;
    return trace_drawn_layered(origin, dir, reach, expected, instance, primitive, id, barycentrics, t, to_world, layered, li,
                               lp, lid, lb, lw);
}
// (round PANES) The triangle the depth's point lies on: of the triangles of the instances `mask` picks (RAY_DRAWN: every
// drawn one; the passes apart are never taken - they write no depth) that a camera ray from `eye` along `dir` meets within the match of the depth's distance
// `expected` (1 unit + 2 % of it - the depth's precision), the one nearest that distance - whatever the drawn rule
// (drawn_kept) would decide about it. The raster decided which surface it drew there and wrote its depth: the rays take
// that one, not their own decision again. Before, a pixel where the two decisions differ - a blended pane's border where
// its alpha crosses the prepass's coverage threshold, a cut-out's texel edge - found no surface (trace_drawn stopped at
// the pane in front, or passed the edge), and every pass fell back to a normal built from the neighbouring depths: on a
// strip one or two pixels wide, another surface's (Training's glass box: the panes' frames lit by the sky through the
// hall's roof - ReSTIR GI's irradiance x 10 000, its strips bright under Ray Reconstruction). Cut-out holes keep no
// candidate where an opacity micromap marks them transparent; elsewhere the nearest distance decides (a fence over its
// wall: the depth is the wall's).
bool depth_triangle(uint mask, vec3 eye, vec3 dir, float expected, out uint instance, out uint primitive, out uint id,
                    out vec2 barycentrics, out float t, out mat4x3 to_world)
{
    instance = 0u;
    primitive = 0u;
    id = 0u;
    barycentrics = vec2(0.0);
    t = expected;
    to_world = mat4x3(1.0);
    float match = 1.0 + 0.02 * expected;
    float best = match;
    bool found = false;
    rayQueryEXT query;
    // (every triangle a candidate - none confirmed: the window is a few units deep)
    bool layer_one = (mask & 0x100u) != 0u;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoOpaqueEXT, mask & 0xFFu, eye, max(expected - match, 0.0), dir,
                          expected + match);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) {
            continue;
        }
        uint i = rayQueryGetIntersectionInstanceIdEXT(query, false);
        uint flags = geometry_record(i).instance_flags;
        if ((flags & RAY_INSTANCE_APART) != 0u ||
            (layer_one && (flags & HIT_INSTANCE_TRANSPARENT) == 0u &&
             material(rayQueryGetIntersectionInstanceCustomIndexEXT(query, false)).reflection_class != HIT_CLASS_WATER)) {
            continue;
        }
        float ct = rayQueryGetIntersectionTEXT(query, false);
        if (abs(ct - expected) <= best) {
            best = abs(ct - expected);
            found = true;
            instance = i;
            primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
            id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
            barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, false);
            t = ct;
            to_world = rayQueryGetIntersectionObjectToWorldEXT(query, false);
        }
    }
    return found;
}
// (round SHEETS - one normal for every pass that starts a ray from the camera's surface) The face of the surface a pixel
// shows: the triangle a camera ray from `eye` toward the depth's point `here` meets there (round PANES: depth_triangle,
// the raster's surface), its geometric normal in the world, turned toward the eye. False where no traced triangle
// lies at the depth's point (within the depth's precision: a surface drawn without a ray-traced copy). Before, the sun's
// shadows, the lamps pass and the occlusion / bounce built the normal from the neighbouring pixels' depths: on a strip one
// or two pixels wide both neighbours are other surfaces, so the strip took the background's normal - its facing test and
// its rays' start (pushed off along that normal) were the background's (Training's glass box: the panes' frames lit
// through the box's walls).
bool camera_face(vec3 eye, vec3 here, out vec3 face)
{
    face = vec3(0.0);
    vec3 to = here - eye;
    float distance = length(to);
    if (!(distance > 0.0)) {
        return false;
    }
    vec3 dir = to / distance;
    uint instance;
    uint primitive;
    uint id;
    vec2 barycentrics;
    float t;
    mat4x3 to_world;
    // (round PANES) the triangle at the depth's point (depth_triangle - a see-through surface in front of it, a glass
    // pane over a frame seen through it, lies outside the match: not the pixel's surface)
    if (!depth_triangle(RAY_DRAWN, eye, dir, distance, instance, primitive, id, barycentrics, t, to_world)) {
        return false;
    }
    HitVertices v;
    if (!hit_vertices(instance, primitive, v)) {
        return false;
    }
    vec3 n = cross(to_world * vec4(v.position[1] - v.position[0], 0.0), to_world * vec4(v.position[2] - v.position[0], 0.0));
    float l = length(n);
    if (!(l > 0.0) || any(isnan(n))) {
        return false;
    }
    n /= l;
    face = dot(n, dir) > 0.0 ? -n : n;
    return true;
}

// (round PT-B - the one light through the seen-through surfaces) The light that gets through the seen-through instances
// (mask 0x80: rt_surface_class.h kSeenThrough) between `origin` and `reach` - each one's expected share
// (hit_blend_transmittance) multiplied in, whatever their order -, of the kinds `mask` asks for: the world's (0x01 /
// 0x04) and the objects' (0x02). The caller has found nothing solid there (ray_light).
const uint RAY_SEEN_THROUGH = 0x80u;  // (kMaskNoShadow)
const uint RAY_WORLD_KINDS = 0x05u;   // (kMaskWorld, kMaskAlphaTested)
const uint RAY_OBJECT_KINDS = 0x02u;  // (kMaskObjects)
const uint RAY_APART_KINDS = 0x08u;   // (round PG: kMaskDrawnApart - the seen-through ones drawn apart with them)
// (round DECAL) A light ray leaves a surface (its face `ray_leaving_face`, set by ray_light_leaving; 0: not known): a
// blended layer lying on that surface - an alpha-blended (HIT_COVERAGE) world triangle facing as the surface does
// (RAY_LAYER_FACING) that the ray meets within RAY_LAYER_LIFT of its origin along the triangle's own normal (the
// raster's layer test: a painted shadow, grime, a stain card a few units off its wall) - is that surface's material
// layer, laid into its albedo (vulkan_surface_light.h), not a cover between it and the light: it lets the light
// through. Before, the light on a wall under its own painted shadow card was cut by the card's alpha - the card
// darkened it twice. A card standing across the surface (a sign's foot) still shades it.
vec3 ray_leaving_face = vec3(0.0);
bool layer_at_origin(uint instance, uint primitive, mat4x3 to_world, vec3 dir, float t)
{
    float face_length = length(ray_leaving_face);
    HitVertices v;
    if (!(face_length > 0.0) || !hit_vertices(instance, primitive, v)) {
        return false;
    }
    vec3 n = cross(to_world * vec4(v.position[1] - v.position[0], 0.0), to_world * vec4(v.position[2] - v.position[0], 0.0));
    float l = length(n);
    return l > 0.0 && abs(dot(n / l, ray_leaving_face / face_length)) >= RAY_LAYER_FACING &&
           t * abs(dot(n / l, dir)) <= RAY_LAYER_LIFT;
}
bool layer_of_origin(uint instance, uint primitive, mat4x3 to_world, vec3 dir, float t)
{
    if (!(dot(ray_leaving_face, ray_leaving_face) > 0.0)) {
        return false; // (a ray leaving no known face: every cut-out blocks, as before)
    }
    uint flags = geometry_record(instance).instance_flags;
    return (flags & HIT_INSTANCE_TRANSPARENT) != 0u && (flags & RAY_INSTANCE_OBJECT) == 0u &&
           layer_at_origin(instance, primitive, to_world, dir, t);
}
// (round LATEGLASS) The glass and water a light ray crosses, for the rays that cross any: each surface's share by the angle
// the ray meets it at - water's by the waves' facet there ((round MIST) the water shader's surface - the path tracer's own
// water hits meet the same one -, not the flat mesh's). A walk of its own, no longer in seen_through_covers' loop: there
// it cost ~0.4 ms of a 2560 x 1440 frame more, in a hall as at Barcelona's harbour.
vec3 seen_through_faces(bool world, bool objects, bool apart, vec3 origin, vec3 dir, float reach)
{
    vec3 through = vec3(1.0);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoOpaqueEXT, RAY_SEEN_THROUGH, origin, 0.0, dir, reach);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) {
            continue;
        }
        uint m = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
        if (material(m).reflection_class != HIT_CLASS_WATER && material(m).reflection_class != HIT_CLASS_GLASS) {
            continue;
        }
        uint i = rayQueryGetIntersectionInstanceIdEXT(query, false);
        uint kinds = geometry_record(i).instance_flags;
        if ((kinds & RAY_INSTANCE_APART) != 0u ? !apart : ((kinds & RAY_INSTANCE_OBJECT) != 0u ? !objects : !world)) {
            continue;
        }
        uint p = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
        HitBlend b = hit_blend(i, p, m, rayQueryGetIntersectionBarycentricsEXT(query, false));
        if (b.kind != HIT_GLASS) {
            continue;
        }
        float cos_theta = 1.0;
        HitVertices v;
        if (hit_vertices(i, p, v)) {
            mat4x3 w = rayQueryGetIntersectionObjectToWorldEXT(query, false);
            vec3 n = cross(w * vec4(v.position[1] - v.position[0], 0.0), w * vec4(v.position[2] - v.position[0], 0.0));
            float l = length(n);
            vec3 at = origin + dir * rayQueryGetIntersectionTEXT(query, false);
            cos_theta = l > 0.0 ? dot(b.water ? water_surface_facet(i, at, n / l, dir) : n / l, dir) : 1.0;
        }
        through *= hit_blend_transmittance(b, cos_theta);
    }
    return through;
}
// The rest of the seen-through surfaces' shares; `faces`: glass or water met too (seen_through_faces to be asked).
// (round GI) `whether`: only whether any light gets through is asked (a resampling weight's visibility - ReSTIR's Z):
// a glass or water candidate's share is then its coverage's alone - its Fresnel reflection (below 1 wherever the ray
// crosses the pane at any angle) can't make it 0, so the pane's face and the waves' facet aren't read. The same answer
// (above 0 or not) as the whole share's.
vec3 seen_through_covers(uint mask, vec3 origin, vec3 dir, float reach, bool whether, inout bool faces)
{
    vec3 through = vec3(1.0);
    bool world = (mask & RAY_WORLD_KINDS) != 0u;
    bool objects = (mask & RAY_OBJECT_KINDS) != 0u;
    bool apart = (mask & RAY_APART_KINDS) != 0u;
    if (reach <= 0.0 || !(world || objects || apart)) {
        return through;
    }
    float from = 0.0;
    // (at most twice more past a layer an opacity micromap committed at the origin - what lies behind it still counts)
    for (uint part = 0u; part < 3u; ++part) {
        rayQueryEXT query;
        rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoneEXT, RAY_SEEN_THROUGH, origin, from, dir, reach);
        while (rayQueryProceedEXT(query)) {
            RAY_CANDIDATE_SEEN(1u);
            if (rayQueryGetIntersectionTypeEXT(query, false) != gl_RayQueryCandidateIntersectionTriangleEXT) {
                continue;
            }
            uint i = rayQueryGetIntersectionInstanceIdEXT(query, false);
            uint kinds = geometry_record(i).instance_flags;
            bool object = (kinds & RAY_INSTANCE_OBJECT) != 0u;
            if ((kinds & RAY_INSTANCE_APART) != 0u ? !apart : (object ? !objects : !world)) {
                continue;
            }
            uint p = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
            uint m = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
            vec2 bc = rayQueryGetIntersectionBarycentricsEXT(query, false);
            HitBlend b = hit_blend(i, p, m, bc);
            if (!object && b.kind == HIT_COVERAGE && b.coverage > 0.0 &&
                layer_at_origin(i, p, rayQueryGetIntersectionObjectToWorldEXT(query, false), dir,
                                rayQueryGetIntersectionTEXT(query, false))) {
                continue;
            }
            if (whether && b.kind == HIT_GLASS) {
                b.kind = HIT_COVERAGE; // (its coverage's share alone - the Fresnel's below 1)
            }
            if (b.kind == HIT_GLASS) {
                faces = true; // (round LATEGLASS: seen_through_faces')
                continue;
            }
            through *= b.kind == HIT_SOLID ? (cutout_kept(i, p, m, bc) ? vec3(0.0) : vec3(1.0))
                                           : hit_blend_transmittance(b, 1.0);
            if (max(through.r, max(through.g, through.b)) <= 0.0) {
                rayQueryTerminateEXT(query);
            }
        }
        // (round OM - vulkan_rt_micromaps.h) a blended world surface's opacity micromap commits where it covers wholly - a
        // share of 0 that its candidate would have given; (round DECAL) unless it is a layer on the ray's own surface
        if (!world || rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionTriangleEXT) {
            return through;
        }
        uint c = rayQueryGetIntersectionInstanceIdEXT(query, true);
        uint flags = geometry_record(c).instance_flags;
        if ((flags & HIT_INSTANCE_TRANSPARENT) == 0u || (flags & RAY_INSTANCE_OBJECT) != 0u) {
            return through;
        }
        float committed = rayQueryGetIntersectionTEXT(query, true);
        if (!layer_at_origin(c, rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                             rayQueryGetIntersectionObjectToWorldEXT(query, true), dir, committed)) {
            return vec3(0.0);
        }
        from = committed * 1.0001 + 1.0e-3;
        if (from >= reach) {
            return through;
        }
    }
    return through;
}
vec3 seen_through_walk(uint mask, vec3 origin, vec3 dir, float reach, bool whether)
{
    bool faces = false;
    vec3 through = seen_through_covers(mask, origin, dir, reach, whether, faces);
    if (faces && max(through.r, max(through.g, through.b)) > 0.0) {
        through *= seen_through_faces((mask & RAY_WORLD_KINDS) != 0u, (mask & RAY_OBJECT_KINDS) != 0u,
                                      (mask & RAY_APART_KINDS) != 0u, origin, dir, reach);
    }
    return through;
}
vec3 seen_through(uint mask, vec3 origin, vec3 dir, float reach) { return seen_through_walk(mask, origin, dir, reach, false); }

// (round PT-B) The light that gets from `origin` to `reach` along `direction`: none past anything solid `mask` picks
// (ray_blocked), else what the seen-through surfaces of its kinds let through (seen_through). Every light ray - the
// sun's shadows, the lamps', the occlusion's, the bounce light's sun rays, the fog's, the relit bake's, the path
// tracer's - takes this one visibility.
vec3 ray_light(uint mask, vec3 origin, vec3 direction, float reach)
{
    if (ray_blocked(mask & ~RAY_SEEN_THROUGH, origin, direction, reach)) {
        return vec3(0.0);
    }
    return seen_through(mask, origin, direction, reach);
}
// The same as one share (a pass that keeps one visibility a ray: the mean of the three channels).
float ray_light_share(uint mask, vec3 origin, vec3 direction, float reach)
{
    vec3 t = ray_light(mask, origin, direction, reach);
    return (t.r + t.g + t.b) * (1.0 / 3.0);
}
// (round DECAL) The same for a ray leaving a surface whose face (its geometric normal, any length; 0: none) is known:
// the blended layers lying on it let the light through (layer_at_origin).
vec3 ray_light_leaving(uint mask, vec3 origin, vec3 face, vec3 direction, float reach)
{
    ray_leaving_face = face;
    vec3 t = ray_light(mask, origin, direction, reach);
    ray_leaving_face = vec3(0.0);
    return t;
}
// (round GI) Whether any light gets through (ray_light_leaving's above 0) - seen_through_walk's `whether`
bool ray_seen_leaving(uint mask, vec3 origin, vec3 face, vec3 direction, float reach)
{
    ray_leaving_face = face;
    bool seen = !ray_blocked(mask & ~RAY_SEEN_THROUGH, origin, direction, reach);
    if (seen) {
        vec3 t = seen_through_walk(mask, origin, direction, reach, true);
        seen = max(t.r, max(t.g, t.b)) > 0.0;
    }
    ray_leaving_face = vec3(0.0);
    return seen;
}
float ray_light_share_leaving(uint mask, vec3 origin, vec3 face, vec3 direction, float reach)
{
    vec3 t = ray_light_leaving(mask, origin, face, direction, reach);
    return (t.r + t.g + t.b) * (1.0 / 3.0);
}
)";
        return text;
    }();
    return made;
}

std::string_view hit_albedo_glsl()
{
    // (round WORLDPAINT) world_paint (engine/gfx/rt_world_paint.h) - the raster's relit draws read the same
    static const std::string made = std::string(rt::kWorldPaintGlsl) + R"(
// (round BIAS) The surface's colour at a hit as the frame's shading has it: its passes composed as the game composes
// them (vulkan_rt_materials.h material_colour), each layer at its own texture coordinate set. Every ray's base colour and
// emission read it - one definition of the surface with the frame.
vec4 hit_composed_colour(uint instance, uint primitive, uint id, vec2 barycentrics, vec2 uv, float vertex_alpha)
{
    Material m = material(id);
    vec2 layer_uv[3];
    for (uint k = 0u; k < 3u; ++k) {
        layer_uv[k] = (m.layer_mode[k] & 255u) != 0u ? hit_uv_set(instance, primitive, barycentrics, (m.layer_mode[k] >> 8) & 15u)
                                                     : uv;
    }
    return material_colour(id, uv, layer_uv, vertex_alpha);
}
// (round BAKEALB - ray cones) A camera ray's footprint: its neighbouring pixels' rays (from `origin`, along dx / dy) and
// the raster's sampling of the same pixel - its level bias (the upscaler's) and anisotropy. most_anisotropy 0: none (the
// most detailed level - a path's later rays, the bake's).
struct HitCone {
    vec3 origin;
    vec3 dx;
    vec3 dy;
    float bias;
    float most_anisotropy;
};
HitCone no_cone()
{
    HitCone c;
    c.origin = vec3(0.0);
    c.dx = vec3(0.0);
    c.dy = vec3(0.0);
    c.bias = 0.0;
    c.most_anisotropy = 0.0;
    return c;
}
// Where a ray from `origin` along `dir` meets the plane of the triangle a, b, c: its barycentrics there (outside the
// triangle too - the coordinates are linear across its plane); false when it runs along the plane.
bool plane_barycentrics(vec3 origin, vec3 dir, vec3 a, vec3 b, vec3 c, out vec2 bary)
{
    bary = vec2(0.0);
    vec3 e1 = b - a;
    vec3 e2 = c - a;
    vec3 n = cross(e1, e2);
    float facing = dot(dir, n);
    if (abs(facing) < 1e-12) {
        return false;
    }
    vec3 p = origin + dir * (dot(a - origin, n) / facing);
    vec3 q = p - a;
    float d11 = dot(e1, e1);
    float d12 = dot(e1, e2);
    float d22 = dot(e2, e2);
    float det = d11 * d22 - d12 * d12;
    if (abs(det) < 1e-20) {
        return false;
    }
    float q1 = dot(q, e1);
    float q2 = dot(q, e2);
    bary = vec2((d22 * q1 - d12 * q2) / det, (d11 * q2 - d12 * q1) / det);
    return true;
}
// The level texture `slot` (read with uv set `set`) is sampled at for the cone's pixel - the raster's mip there (ray
// differentials: the neighbouring pixels' rays met on the triangle's plane, their coordinates' change).
float hit_cone_level(uint instance, uint primitive, uint slot, uint set, vec2 barycentrics, vec3 a, vec3 b, vec3 c,
                     HitCone cone)
{
    vec2 bx;
    vec2 by;
    if (!plane_barycentrics(cone.origin, cone.dx, a, b, c, bx) || !plane_barycentrics(cone.origin, cone.dy, a, b, c, by)) {
        return 0.0;
    }
    vec2 uv = hit_uv_set(instance, primitive, barycentrics, set);
    return max(texture_level(slot, hit_uv_set(instance, primitive, bx, set) - uv, hit_uv_set(instance, primitive, by, set) - uv,
                             cone.bias, cone.most_anisotropy), 0.0);
}
// (round BAKEALB) The material's composed colour at a hit, decoded (linear): what a lamp drawn in it emits by, and -
// hit_albedo_at - its albedo. With a cone (a camera ray's: the triangle's world corners a, b, c) each pass at
// its texture's level for the pixel - the raster's mips, so the rays' primary and the raster's albedo are one; without,
// every pass at its most detailed level.
const uint HIT_INSTANCE_OWN_COLOUR = 2048u; // (round FIREFLY: rt::kOwnColour - a particle's vertex colour its own)
// (round FIREFLY - rt::kOwnColour: a particle) The composed colour `linear` with the instance's own vertex colour, as the
// draw makes it (ff_shaders.cpp share_front, round STILL): the composed colour is the program's under the game's neutral
// v0 0.5 and the program is linear in the vertex colour - x 2 v0 on the colour as drawn (display), then decoded. Before,
// every ray met a particle with its material's colour alone: Training's grate smoke (its colour 19, 33, 20) a grey haze
// to the light rays, the bounce and the path tracer, a dark green one to the raster. Any other instance: as it is.
vec3 hit_own_colour(uint instance, uint primitive, vec2 barycentrics, vec3 linear)
{
    if ((geometry_record(instance).instance_flags & HIT_INSTANCE_OWN_COLOUR) == 0u) {
        return linear;
    }
    HitVertices v;
    if (!hit_vertices(instance, primitive, v) || (v.flags & GEOMETRY_COLOUR) == 0u) {
        return linear;
    }
    return linear_from_display(clamp(display_from_linear(linear) * 2.0 * hit_colour(v, barycentrics).rgb, 0.0, 1.0));
}
// (round WORLDPAINT - engine/gfx/rt_world_paint.h) A world surface painted by its vertex colours (round WORLDPAINT3: its
// light store's paint word - light_store.h kStorePaintWord, the level's own colour, the same on a triangle's three
// corners): the composed colour `linear` with the paint's chromaticity at its luminance x its brightness (world_paint), as
// the raster's relit draw makes it (ff_shaders.cpp v_world_paint). Any other: as it is.
vec3 hit_world_paint(uint instance, uint primitive, vec2 barycentrics, vec3 linear)
{
    GeometryRecord g = geometry_record(instance);
    uvec3 corners;
    if (!geometry_triangle(g, primitive, corners) || !geometry_light_corners(g, corners)) {
        return linear;
    }
    float weights[3] = float[3](1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    vec4 paint = vec4(0.0);
    for (uint k = 0u; k < 3u; ++k) {
        uint word = geometry_word(g.light_address, corners[k] * LIGHT_STORE_BYTES + 8u);
        if ((word >> 24) == 0u) {
            return linear;
        }
        paint += unpackUnorm4x8(word).zyxw * weights[k];
    }
    return world_paint(linear, paint);
}
vec3 hit_texel_at(uint instance, uint primitive, uint id, vec2 barycentrics, vec2 uv, float vertex_alpha, vec3 a,
                  vec3 b, vec3 c, HitCone cone)
{
    if (!(cone.most_anisotropy > 0.0)) {
        return hit_world_paint(instance, primitive, barycentrics,
                               hit_own_colour(instance, primitive, barycentrics,
                                              linear_from_display(clamp(hit_composed_colour(instance, primitive, id,
                                                                                            barycentrics, uv,
                                                                                            vertex_alpha).rgb, 0.0, 1.0))));
    }
    Material m = material(id);
    vec2 layer_uv[3];
    float layer_lod[3];
    for (uint k = 0u; k < 3u; ++k) {
        layer_uv[k] = uv;
        layer_lod[k] = 0.0;
        if ((m.layer_mode[k] & 255u) != 0u) {
            uint set = (m.layer_mode[k] >> 8) & 15u;
            layer_uv[k] = hit_uv_set(instance, primitive, barycentrics, set);
            layer_lod[k] = hit_cone_level(instance, primitive, m.layer_texture[k], set, barycentrics, a, b, c, cone);
        }
    }
    vec4 first = material_texel_lod(id, uv, hit_cone_level(instance, primitive, m.texture_slot, m.uv_set, barycentrics,
                                                            a, b, c, cone));
    return hit_world_paint(instance, primitive, barycentrics,
                           hit_own_colour(instance, primitive, barycentrics,
                                          linear_from_display(clamp(material_colour_from_lod(id, first, layer_uv, layer_lod,
                                                                                             vertex_alpha).rgb, 0.0, 1.0))));
}
// (round BAKEALB, round MATALB - one albedo definition) The material's albedo at a hit: its composed colour as
// painted (material_albedo), never the light store's tint. hit_surface's
// base_colour; the relit bake's bounce rays (the ray probe's hit albedo) read it too - what a hit reflects of the light
// it receives.
vec3 hit_albedo_at(uint instance, uint primitive, uint id, vec2 barycentrics, vec2 uv, float vertex_alpha, vec3 a,
                   vec3 b, vec3 c, HitCone cone)
{
    return material_albedo(id, hit_texel_at(instance, primitive, id, barycentrics, uv, vertex_alpha, a, b, c, cone));
}
vec3 hit_albedo(uint instance, uint primitive, uint id, vec2 barycentrics)
{
    HitVertices v;
    if (!hit_vertices(instance, primitive, v)) {
        return vec3(0.0);
    }
    vec2 uv = hit_uv_set(instance, primitive, barycentrics, material(id).uv_set);
    return hit_albedo_at(instance, primitive, id, barycentrics, uv, hit_colour(v, barycentrics).a, vec3(0.0), vec3(0.0),
                         vec3(0.0), no_cone());
}
)";
    return made;
}

std::string_view emitter_faces_glsl()
{
    // (round VEIL: split out of hit_surface_glsl - it reads no scene table)
    static const std::string made = "const float EMITTER_FRONT_SIGN = " + std::to_string(rt::kFrontFaceSign) + ";\n" + R"(
// The cosine at an emitting triangle (`across`: (b - a) x (c - a) of its corners in the world, wound as drawn) toward the
// unit direction `toward` leaving it, by the faces it sends from (`faces`, emitter_faces: 2 both - |cos|; 1 its front, -1
// (round LD3) its back - that face's cosine, 0 behind it).
float emitter_cos(float faces, vec3 across, vec3 toward)
{
    float l = length(across);
    float c = l > 0.0 ? dot(across, toward) / l : 0.0;
    return faces > 1.5 ? abs(c) : max(c * EMITTER_FRONT_SIGN * (faces < 0.0 ? -1.0 : 1.0), 0.0);
}
// How many faces send (both: 2) - an emitter's power is that x pi A L.
float emitter_face_count(float faces)
{
    return faces > 1.5 ? 2.0 : 1.0;
}
)";
    return made;
}

std::string_view hit_surface_glsl()
{
    // (path tracing, stage 1 - P1: one hit surface; vulkan_rt_scene.h) The painted surface's values and the metal's
    // least F0 are the material table's (rt_material_table.h), written in as constants.
    static const std::string made = [] {
        std::string text = "const float HIT_SURFACE_F0 = " +
                           std::to_string(std::get<0>(rt::material_f0(rt::MaterialKind::kPainted))) +
                           ";\nconst float HIT_SURFACE_ROUGHNESS = " +
                           std::to_string(rt::material_values(rt::MaterialKind::kPainted).roughness) +
                           ";\nconst float HIT_SURFACE_METAL_F0 = " + std::to_string(kHitMetalF0) +
                           ";\nconst uint HIT_MASK_CLEAR = " + std::to_string(rt::kMaskClear) + "u;\n";
        // (round U2) the in-place classes' materials laid on a surface by its coat share (rt_surface_class.h
        // in_place_material - the raster's coat takes the same table: round SHINE's lacquer for a shine mask, the
        // material table's glass and water): F0 and roughness
        text += rt::in_place_materials_glsl("HIT_IN_PLACE", "hit_in_place_material");
        text += hit_albedo_glsl();     // (round BAKEALB: the albedo, the relit bake's bounce rays' too)
        text += emitter_faces_glsl(); // (round VEIL: the emitters' faces - one copy, the forward pass's lamps read it too)
        text += R"(
const uint HIT_RELIT_WORLD = 0u;
const uint HIT_BAKED_WORLD = 1u;
const uint HIT_OBJECT = 2u;
const uint HIT_KIND_DIELECTRIC = 0u;
const uint HIT_KIND_METAL = 1u;
const uint HIT_INSTANCE_OBJECT = 32u; // (rt::kObject)
struct HitSurface {
    vec3 position;
    vec3 normal;
    vec3 shading_normal;
    vec3 base_colour;
    BrdfMaterial material;
    uint kind;
    float alpha;
    bool cut_out;
    vec3 emitted;
    uint origin;
    float area;
    bool hidden;
    float lift; // (round RR4 - rt_brdf.h smooth_lift) the smooth surface's height over the triangle at the point
};
// (round PT4b) The light a surface's store sends at a point: its emission x (round SUBPIX - one emission map) the mesh's
// emission map at `uv`, level `lod` (engine/gfx/rt_emission_map.h: the lamp texels' linear colour, each level the mean
// of the emission - a cone-filtered hit sends the footprint's mean, the flux kept), with the material's sampler (its
// addressing). hit_surface's `emitted` and hit_emission's: one emission - the draws' (ff_shaders.cpp's relit branch) and
// the bake's (rt_record.cpp emission_texels) through the same map. Before, the lamp-texel test ran on the texel filtered
// at the cone's level: a footprint with lamp texels among darker ones sent nothing. No map: no emission.
vec3 store_emission(uint instance, uint id, vec3 emit, vec2 uv, float lod)
{
    uint slot = geometry_record(instance).emission_slot;
    if (slot == 0u) {
        return vec3(0.0);
    }
    uint chosen = min(material(id).sampler_index, 31u);
    return emit * textureLod(sampler2D(material_textures[nonuniformEXT(slot)], material_samplers[nonuniformEXT(chosen)]), uv,
                             lod).rgb;
}
// (round EMIT - an emitter's faces; round LD3 - its light's own) The faces an emitting triangle (`primitive` of
// `instance`) sends its light from: its light's (the light file's `faces`, in its light store's flags - light_store.h
// kStoreFacesShift; its corners agree): 2 both, 1 its front ((b - a) x (c - a) x EMITTER_FRONT_SIGN, rt_scene.h
// kFrontFaceSign - the face the game draws one-sided), -1 its back; none given - its front. Whatever its material: a
// troffer drawn two-sided sends down only when its light says so. Its luminance is its light's flux over the area of the
// faces it sends from (rt_light_world.cpp measure_entry), so its flux is emitter_face_count x pi x its area x its
// luminance - never doubled. (Round EMIT took the material's sides; before it, every emitter sent from both faces.)
float emitter_faces(uint instance, uint primitive)
{
    GeometryRecord g = geometry_record(instance);
    uvec3 corners;
    if (!geometry_triangle(g, primitive, corners) || !geometry_light_corners(g, corners)) {
        return 1.0;
    }
    uint code = 0u;
    for (uint k = 0u; k < 3u; ++k) {
        code |= (geometry_word(g.light_address, corners[k] * LIGHT_STORE_BYTES) >> 8) & 3u; // (light_store.h: the flags' green)
    }
    return code == 3u ? 2.0 : (code == 2u ? -1.0 : 1.0);
}
// (round PT4b) The light a triangle of the world sends at a point (hit_surface's `emitted` alone - no normals, no
// material: ReSTIR DI's target evaluates it at every candidate); false where nothing is there (a cut-out texel, a hidden
// mesh). (Round P10) An object's from its store as a world mesh's: an object drawn with its own colours is relit where it
// stands (its tint and emission taken apart by the bake); one without a store sends nothing.
// (round PERF2) With the triangle's corners already read (`v` - hit_vertices of the same instance and primitive): the
// texture's texel read once for the drawn alpha and the composed colour, the first uv set taken from the corners, and
// no colour work where the store emits nothing there - the same light (ReSTIR DI evaluates it at every candidate).
vec2 hit_uv_of(HitVertices v, vec2 barycentrics)
{
    float weights[3] = float[3](1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    vec2 uv = vec2(0.0);
    for (uint k = 0u; k < 3u; ++k) {
        uv += v.uv[k] * weights[k];
    }
    return uv;
}
// (round SUBPIX) ... with the emission map read at `lod` (the light list's emitter power: a sub-triangle's mean)
bool hit_emission_lod_of(uint instance, uint primitive, uint id, vec2 barycentrics, HitVertices v, float lod,
                         out vec3 emitted)
{
    emitted = vec3(0.0);
    Material surface = material(id);
    // (hit_uv_set's set 0 - and a set the mesh lacks - is the corners' first: hit_vertices')
    uint sets = (v.flags >> 8) & 15u;
    vec2 uv = surface.uv_set == 0u || surface.uv_set >= sets ? hit_uv_of(v, barycentrics)
                                                            : hit_uv_set(instance, primitive, barycentrics, surface.uv_set);
    float vertex_alpha = hit_colour(v, barycentrics).a;
    vec4 first = material_texel_lod(id, uv, 0.0);
    float drawn_alpha = material_drawn_alpha_from(id, first, vertex_alpha);
    if (!material_alpha_passes(id, drawn_alpha)) {
        return false;
    }
    vec3 emit;
    uint texels;
    bool hidden;
    if (!hit_store(instance, primitive, barycentrics, emit, texels, hidden)) {
        return true;
    }
    if (hidden) {
        return false;
    }
    if (!(max(emit.r, max(emit.g, emit.b)) > 0.0)) {
        return true; // (store_emission: emit x anything - none)
    }
    emitted = store_emission(instance, id, emit, uv, lod);
    return true;
}
// (round SUBPIX) a point's emission: the map's level 0 (a point on the triangle, as ReSTIR DI samples it)
bool hit_emission_of(uint instance, uint primitive, uint id, vec2 barycentrics, HitVertices v, out vec3 emitted)
{
    return hit_emission_lod_of(instance, primitive, id, barycentrics, v, 0.0, emitted);
}
bool hit_emission(uint instance, uint primitive, uint id, vec2 barycentrics, out vec3 emitted)
{
    emitted = vec3(0.0);
    HitVertices v;
    if (!hit_vertices(instance, primitive, v)) {
        return false;
    }
    return hit_emission_of(instance, primitive, id, barycentrics, v, emitted);
}
// (round SHINE - rt_scene.h kReflectCoat) A shine mask's coat at a hit: the material's reflectivity x the share of its
// environment pass its covering passes leave there (rt::Material::mask_passes - each one's texel alpha a, the texel's
// own or x the vertex alpha doubled, held to 1: 1 - a for kMaskClear, a for kMaskOpaque), each mask texture at its level
// for the cone (none: its most detailed) - the reflections pass's environment_mask, as a material's layer.
float hit_coat_share(uint instance, uint primitive, uint id, vec2 barycentrics, HitVertices v, vec3 a, vec3 b, vec3 c,
                     HitCone cone)
{
    Material m = material(id);
    float share = clamp(m.reflectivity, 0.0, 1.0);
    float vertex_alpha = (v.flags & GEOMETRY_COLOUR) != 0u ? hit_colour(v, barycentrics).a * 2.0 : 1.0;
    for (uint k = 0u; k < 3u; ++k) {
        uint mode = m.mask_mode[k];
        uint kind = mode & 15u;
        if (kind == 0u) {
            continue;
        }
        uint set = (mode >> 4) & 15u;
        vec2 uv = hit_uv_set(instance, primitive, barycentrics, set);
        float lod = cone.most_anisotropy > 0.0 ? hit_cone_level(instance, primitive, m.mask_texture[k], set, barycentrics,
                                                                a, b, c, cone)
                                               : 0.0;
        float alpha = material_mask_alpha(id, k, uv, lod);
        if ((mode & 256u) == 0u) {
            alpha = clamp(alpha * vertex_alpha, 0.0, 1.0);
        }
        share *= kind == HIT_MASK_CLEAR ? 1.0 - alpha : alpha;
    }
    return clamp(share, 0.0, 1.0);
}
bool hit_surface_at(uint instance, uint primitive, uint id, vec2 barycentrics, mat4x3 object_to_world, vec3 direction,
                    HitCone cone, out HitSurface s)
{
    s.position = vec3(0.0);
    s.normal = -direction;
    s.shading_normal = -direction;
    s.base_colour = vec3(0.0);
    s.material = brdf_material(vec3(0.0), vec3(HIT_SURFACE_F0), HIT_SURFACE_ROUGHNESS);
    s.kind = HIT_KIND_DIELECTRIC;
    s.alpha = 1.0;
    s.cut_out = false;
    s.emitted = vec3(0.0);
    s.origin = HIT_BAKED_WORLD;
    s.area = 0.0;
    s.hidden = false;
    s.lift = 0.0;
    HitVertices v;
    if (!hit_vertices(instance, primitive, v)) {
        return false;
    }
    vec3 a = object_to_world * vec4(v.position[0], 1.0);
    vec3 b = object_to_world * vec4(v.position[1], 1.0);
    vec3 c = object_to_world * vec4(v.position[2], 1.0);
    float w0 = 1.0 - barycentrics.x - barycentrics.y;
    s.position = a * w0 + b * barycentrics.x + c * barycentrics.y;
    vec3 across = cross(b - a, c - a);
    float twice = length(across);
    s.area = 0.5 * twice;
    vec3 n = twice > 0.0 ? across / twice : -direction;
    if (dot(n, direction) > 0.0) {
        n = -n;
    }
    s.normal = n;
    s.shading_normal = n;
    vec3 corner_normals[3];
    if (hit_corner_normals(instance, primitive, corner_normals)) {
        mat3 normal_to_world = transpose(inverse(mat3(object_to_world)));
        vec3 smooth_n = normal_to_world *
                        (corner_normals[0] * w0 + corner_normals[1] * barycentrics.x + corner_normals[2] * barycentrics.y);
        float smooth_length = length(smooth_n);
        if (smooth_length > 1e-12 && !any(isnan(smooth_n))) {
            smooth_n /= smooth_length;
            // (round POP - rt_brdf.h shading_normal: a vertex normal far from its face is no smoothing of it)
            s.shading_normal = brdf_shading_normal(dot(smooth_n, n) < 0.0 ? -smooth_n : smooth_n, n);
            // (round RR4 - rt_brdf.h smooth_lift) where a light ray below the triangle's plane starts from here
            s.lift = brdf_smooth_lift(s.position, n, a, b, c, vec3(w0, barycentrics.x, barycentrics.y),
                                      normal_to_world * corner_normals[0], normal_to_world * corner_normals[1],
                                      normal_to_world * corner_normals[2]);
        }
    }
    Material surface = material(id);
    vec2 uv = hit_uv_set(instance, primitive, barycentrics, surface.uv_set);
    vec3 linear = hit_texel_at(instance, primitive, id, barycentrics, uv, hit_colour(v, barycentrics).a, a, b, c, cone);

    vec3 albedo = material_albedo(id, linear); // (round MATALB: hit_albedo_at's)
    // (stage 3: the alpha the game draws and tests - material_drawn_alpha -, not x the pass's fixed alpha)
    s.alpha = material_drawn_alpha(id, uv, hit_colour(v, barycentrics).a);
    s.cut_out = !material_alpha_passes(id, s.alpha);
    GeometryRecord record = geometry_record(instance);
    bool object = (record.instance_flags & HIT_INSTANCE_OBJECT) != 0u;
    vec3 emit;
    uint texels;
    bool hidden;
    // (round P10 - objects relit) one surface whoever drew it: a store (the world's meshes and the objects drawn with their
    // own colours, taken apart by the bake) gives the emission; the albedo is the material's either way (round ALBEDO:
    // one albedo definition - an object the game lights has its texel too, never x its vertex colour: 0.5, the game's
    // neutral under its doubled light, made it 0.22 of its texture; ff_shaders.cpp surface_finish likewise)
    if (hit_store(instance, primitive, barycentrics, emit, texels, hidden)) {
        s.origin = HIT_RELIT_WORLD;
        s.hidden = hidden;
        // (round MATALB: the albedo the material's alone - the store's tint, the original's colours over the bake's light
        // model, is the original's light, not the surface's; an albedo at most 1 - material_albedo)
        s.base_colour = albedo;
        // (round SUBPIX) the emission map read at the colour texture's level for the cone (the same size: the same level)
        s.emitted = max(emit.r, max(emit.g, emit.b)) > 0.0
                        ? store_emission(instance, id, emit, uv,
                                         hit_cone_level(instance, primitive, surface.texture_slot, surface.uv_set,
                                                        barycentrics, a, b, c, cone))
                        : vec3(0.0);
        // (round EMIT) a ray that meets an emitter from a face it doesn't send from sees none of its light
        // (emitter_faces - round LD3: its light's)
        if (!(emitter_cos(emitter_faces(instance, primitive), across, -direction) > 0.0)) {
            s.emitted = vec3(0.0);
        }
    } else {
        s.origin = object ? HIT_OBJECT : HIT_BAKED_WORLD;
        s.base_colour = albedo;
    }
    bool metal = false;
    if (!material_known(id) || surface.f0 <= 0.0) {
        s.material = brdf_material(s.base_colour, vec3(HIT_SURFACE_F0), HIT_SURFACE_ROUGHNESS);
    } else {
        float r = surface.roughness;
        if (surface.f0 >= HIT_SURFACE_METAL_F0) {
            s.kind = HIT_KIND_METAL;
            metal = true;
            s.material = brdf_material(vec3(0.0), s.base_colour, r);
        } else {
            s.material = brdf_material(s.base_colour, vec3(surface.f0), r);
        }
    }
    uint in_place = hit_in_place_material(surface.reflection_class);
    if (in_place != HIT_IN_PLACE_NONE) {
        // (round SHINE) a shine mask's coat laid on the material by its share - the layered material's parameters blended
        // by its coverage, as the DBuffer's layers are (camera_surface): F0 and roughness toward the lacquer's.
        // (Round U2) Every in-place class the same way - glass and water toward the material table's glass and water -
        // so their reflection is the surface's own specular lobe: ReSTIR GI's sample and the one denoiser's, on both
        // layers (ff_shaders.cpp surface_coat_layer is the raster's twin).
        // Water is water wherever its class is (z 1 - always physical: its own material, not a shine by the game's
        // environment pass's strength); glass and a coat by their share.
        vec3 laid = HIT_IN_PLACE[in_place];
        float coat = laid.z > 0.5 ? 1.0 : hit_coat_share(instance, primitive, id, barycentrics, v, a, b, c, cone);
        s.material.f0 = mix(s.material.f0, vec3(laid.x), coat);
        s.material.roughness = mix(s.material.roughness, laid.y, coat);
        // (the coat is a dielectric's: where it lies on a bare metal the surface is as much less of a metal - its colour
        // a diffuse one again, by the coat's share; before, neither: black)
        if (metal) {
            s.material.albedo = s.base_colour * coat;
        }
    }
    return true;
}
bool hit_surface(uint instance, uint primitive, uint id, vec2 barycentrics, mat4x3 object_to_world, vec3 direction,
                 out HitSurface s)
{
    return hit_surface_at(instance, primitive, id, barycentrics, object_to_world, direction, no_cone(), s);
}
// (round BAKEALB - one layer set) A camera ray's surface: trace_drawn's (its `expected` depth), its passes at the cone's
// levels, and the blended world layer lying on it (a painted line, a grime card - trace_drawn_layered) laid over its
// material by the layer's drawn alpha - albedo, F0 and roughness, the DBuffer's blend the raster lays it with (round
// DECAL: kLightLayerWrite), so the rays' primary and the raster's albedo hold the same layer.
bool camera_surface(vec3 eye, vec3 dir, float reach, float expected, HitCone cone, out uint instance, out uint primitive,
                    out uint id, out vec2 barycentrics, out float t, out mat4x3 to_world, out HitSurface h)
{
    bool layered;
    uint li;
    uint lp;
    uint lid;
    vec2 lb;
    mat4x3 lw;
    h.hidden = true;
    if (!trace_drawn_layered(eye, dir, reach, expected, instance, primitive, id, barycentrics, t, to_world, layered, li, lp,
                             lid, lb, lw) ||
        (expected >= 0.0 && abs(t - expected) > 1.0 + 0.02 * expected) ||
        !hit_surface_at(instance, primitive, id, barycentrics, to_world, dir, cone, h)) {
        return false;
    }
    HitSurface layer;
    if (layered && !h.hidden && hit_surface_at(li, lp, lid, lb, lw, dir, cone, layer) && !layer.hidden && !layer.cut_out) {
        float a = clamp(layer.alpha, 0.0, 1.0);
        h.base_colour = mix(h.base_colour, layer.base_colour, a);
        h.material.albedo = mix(h.material.albedo, layer.material.albedo, a);
        h.material.f0 = mix(h.material.f0, layer.material.f0, a);
        h.material.roughness = mix(h.material.roughness, layer.material.roughness, a);
    }
    return true;
}

)";
        return text;
    }();
    return made;
}

VkBufferUsageFlags ray_tracing_buffer_usage(const Backend& state)
{
    return state.context.ray_tracing_enabled()
               ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
               : 0;
}

void restart_temporal_state_locked(Backend& state)
{
    rt_effects_reset_history(state);
    rt_gi_reset_history(state);
    rt_fog_reset_history(state);
    rt_sky_reset_history();
    forget_restir_history_locked();
    forget_restir_gi_history_locked();
    forget_front_layer_history_locked();
    forget_denoise_history_locked(); // (round DENOISE)
    upscale_reset_history_locked();
}

namespace {
uint64_t& light_sequence_base()
{
    static uint64_t base = 0;
    return base;
}
} // namespace

void restart_light_sequence_locked(Backend& state)
{
    restart_temporal_state_locked(state);
    restart_restir_sequence_locked();
    restart_restir_gi_sequence_locked();
    light_sequence_base() = state.frames.serial();
}

uint32_t light_sequence_frame(const Backend& state)
{
    return static_cast<uint32_t>(state.frames.serial() - light_sequence_base());
}

void create_ray_tracing(Backend& state)
{
    Scene& made = scene();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(state.context.physical_device(), &properties);
    made.device_name = std::data(properties.deviceName);
    if (!state.context.ray_tracing_enabled() || !state.draws_made) {
        const std::string why = missing_for_ray_tracing(state);
        get_log("vulkan: ray tracing off on %s: %s", made.device_name.c_str(), why.c_str());
        return;
    }
    if (!state.ray_tracing_wanted) { // (round LIVELOOK)
        get_log("vulkan: ray tracing off on %s: [Graphics] ray_tracing=0 (the device has it - it can be turned on while "
                "the game runs)",
                made.device_name.c_str());
        return;
    }
    made.device = state.context.device();
    micromaps_create(state); // (round OM: before any pass's shaders are made - they say whether they meet micromaps)
    VkPhysicalDeviceAccelerationStructurePropertiesKHR structures{};
    structures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 asked{};
    asked.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    asked.pNext = &structures;
    vkGetPhysicalDeviceProperties2(state.context.physical_device(), &asked);
    made.scratch_alignment = std::max<VkDeviceSize>(structures.minAccelerationStructureScratchOffsetAlignment, 1);
    const VkQueryPoolCreateInfo queries{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                        .pNext = nullptr,
                                        .flags = 0,
                                        .queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                        .queryCount = kCompactionQueries,
                                        .pipelineStatistics = 0};
    if (vkCreateQueryPool(made.device, &queries, nullptr, &made.queries) != VK_SUCCESS) {
        made.queries = VK_NULL_HANDLE; // (built, not compacted)
    }
    made.free_queries.clear();
    if (made.queries != VK_NULL_HANDLE) {
        for (uint32_t i = kCompactionQueries; i > 0; --i) {
            made.free_queries.push_back(i - 1);
        }
    }
    made.installed = true;
    made.last_log = seconds_now();
    install_surface_light(); // (round V: the world lit per surface - vulkan_surface_light.h)
    install_path_reference(); // (path tracing, stage 1: the reference - vulkan_path_reference.h)
    install_restir_di();      // (path tracing, stage 4: the lamps by ReSTIR DI - vulkan_restir_di.h)
    install_restir_gi();      // (path tracing, stage 5: the indirect light by ReSTIR GI - vulkan_restir_gi.h)
    install_front_layer();    // (round FL: see-through surfaces lit by the light list - vulkan_front_layer.h)
    install_denoiser();       // (round DENOISE: ReSTIR's light denoised without Ray Reconstruction - vulkan_denoise.h)
    rt::set_ray_tracing(&made.backend);
    get_log("vulkan: ray tracing on (%s): acceleration structures and ray queries; at most %llu instances, scratch "
            "aligned to %u",
            made.device_name.c_str(), static_cast<unsigned long long>(structures.maxInstanceCount),
            structures.minAccelerationStructureScratchOffsetAlignment);
}

void rt_scene_buffer_released_locked(Backend& state, const Buffer* buffer)
{
    Scene& made = scene();
    if (!made.installed || buffer == nullptr) {
        return;
    }
    rows_changed(made); // (round PERSIST: a row may name it - kept rows are made again)
    // (each is an owner that let its buffer go before telling the ray tracing - its mesh or stream would otherwise be
    // read through whatever buffer the Gpu makes next at the same address; the first few named, all counted in the
    // scene's line)
    constexpr uint64_t kNamedAtMost = 3;
    for (auto it = made.light_streams.begin(); it != made.light_streams.end();) {
        if (object(it->second) == buffer) {
            if (made.stats.released_first_streams++ < kNamedAtMost) {
                get_log("vulkan: ray tracing: mesh %u's light stream was released while still given to it - taken back",
                        it->first);
            }
            it = made.light_streams.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [id, mesh] : made.meshes) {
        // (round RAMP1) its normals' stream gone: the mesh stays, shaded by its triangles
        if (mesh.geometry.normal_stream != nullptr && object(mesh.geometry.normal_stream) == buffer) {
            mesh.geometry.normal_stream = nullptr;
        }
        if (object(mesh.geometry.vertices) != buffer && object(mesh.geometry.indices) != buffer) {
            continue;
        }
        if (made.stats.released_first_meshes++ < kNamedAtMost) {
            get_log("vulkan: ray tracing: mesh %u's buffers were released before it was - left out (more counted in "
                    "the scene's line)",
                    id);
        }
        forget_mesh(state, made, &mesh);
        mesh.refused = true;
        mesh.built = false;
        mesh.needs_build = false;
        mesh.needs_refit = false;
        mesh.geometry.vertices = nullptr; // (never followed again: a buffer made at the same address is another)
        mesh.geometry.indices = nullptr;
    }
}

void rt_scene_buffer_made_locked()
{
    Scene& made = scene();
    if (made.installed) {
        rows_changed(made);
    }
}

void set_scene_rows(SceneRowsMode mode)
{
    const std::scoped_lock lock(backend().mutex);
    scene().rows_mode = mode;
}

void release_ray_tracing(Backend& state)
{
    Scene& made = scene();
    if (!made.installed) {
        return;
    }
    // (round LIVELOOK: whatever is installed goes - this backend, or the contract check in front of it, devtools/rt_check.h,
    // which puts itself in front of whatever is installed again)
    rt::set_ray_tracing(nullptr);
    uninstall_surface_light(); // (round V)
    release_surface_light(state);
    uninstall_front_layer(); // (round FL)
    release_front_layer(state);
    release_layer_tiles(state); // (round U1 LAYERS: layer 0's tile list)
    uninstall_denoiser(); // (round DENOISE)
    release_denoiser(state);
    uninstall_path_reference(); // (path tracing, stage 1)
    release_path_reference(state);
    uninstall_restir_di(); // (path tracing, stage 4)
    release_restir_di(state);
    uninstall_restir_gi(); // (path tracing, stage 5)
    release_restir_gi(state);
    rt_shadows_set_scene_locked(VK_NULL_HANDLE);
    cel_set_scene_locked(VK_NULL_HANDLE); // (added by cel shading)
    rt_effects_set_scene_locked(VK_NULL_HANDLE);
    rt_fog_set_scene_locked(VK_NULL_HANDLE);
    count_bytes(made);
    log_scene(made, true);
    // (the device is idle: release_device_objects waited for it)
    for (auto& [id, mesh] : made.meshes) {
        forget_mesh(state, made, &mesh);
    }
    made.meshes.clear();
    made.mesh_rows.clear(); // (round PERSIST: they name the Meshes)
    made.places.clear();
    rows_changed(made);
    made.light_streams.clear();
    made.alpha_refs.clear();
    made.reflective.clear();
    for (FrameScene& frame : made.frames) {
        retire_structure(state, &frame.tlas);
        retire(state, VK_NULL_HANDLE, &frame.instances);
        retire(state, VK_NULL_HANDLE, &frame.geometry);
        retire(state, VK_NULL_HANDLE, &frame.object_lights);
        retire(state, VK_NULL_HANDLE, &frame.water_surfaces); // (round WAVES)
        frame = FrameScene{};
    }
    retire(state, VK_NULL_HANDLE, &made.scratch);
    for (LaterProbe& each : made.later) { // (added for probe_later: the device is idle here)
        state.memory.destroy_buffer(&each.hits);
    }
    made.later.clear();
    destroy_probe_pass(made);
    micromaps_release(state); // (round OM)
    made.micromap_writes = ~0ULL;
    made.micromap_changes = ~0ULL;
    if (made.queries != VK_NULL_HANDLE) {
        vkDestroyQueryPool(made.device, made.queries, nullptr);
    }
    made.queries = VK_NULL_HANDLE;
    made.free_queries.clear();
    made.scratch_bytes = 0;
    made.scratch_address = 0;
    made.any_built = false;
    made.installed = false;
    made.stats = SceneStats{};
    made.device = nullptr;
}

bool ray_tracing_running(const Backend& state)
{
    return state.context.ray_tracing_enabled() && scene().installed;
}

void set_ray_tracing_running(bool on)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    state.ray_tracing_wanted = on;
    Scene& made = scene();
    if (!state.device_made || !state.context.ray_tracing_enabled() || on == made.installed) {
        return; // (decided when the device is made; or nothing to change)
    }
    const auto start = std::chrono::steady_clock::now();
    if (on) {
        create_ray_tracing(state); // (the next frame records the world and builds its structures: rt_record.h)
    } else {
        // (the structures and the passes' images are named by frames still in flight: the device idle first, as when
        // its objects are released - release_device_objects)
        finish_work(state);
        vkDeviceWaitIdle(state.context.device());
        release_ray_tracing(state);
        restart_temporal_state_locked(state); // (the upscaler's history: the frames before were drawn by the other look)
    }
    get_log("vulkan: ray tracing %s while the game runs ([Graphics] ray_tracing=%d) - %.1f ms", on ? "installed" : "released",
            on ? 1 : 0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

TraceResult trace_rays_now(std::span<const TracedRay> rays, std::vector<TracedHit>* hits)
{
    hits->clear();
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    if (!made.installed) {
        return TraceResult::kNoRayTracing;
    }
    if (!made.any_built) {
        return TraceResult::kNoScene;
    }
    if (rays.empty()) {
        return TraceResult::kTraced;
    }
    if (!make_probe_pass(made, state)) {
        return TraceResult::kFailed;
    }
    // the frame's work (the TLAS's build among it) run first
    if (!finish_work(state)) {
        return TraceResult::kFailed;
    }
    const FrameScene& frame = core::at(made.frames, made.current);
    DeviceBuffer ray_buffer;
    DeviceBuffer hit_buffer;
    if (!make_probe_buffers(state, rays, &ray_buffer, &hit_buffer)) {
        return TraceResult::kFailed;
    }
    const auto count = static_cast<uint32_t>(rays.size());
    write_probe_set(made, frame, ray_buffer, hit_buffer);
    const bool ran =
        state.memory.submit_now([&](VkCommandBuffer commands) { record_probe(state, made, commands, count); });
    if (ran) {
        read_hits(state, hit_buffer, rays.size(), hits);
    }
    state.memory.destroy_buffer(&ray_buffer);
    state.memory.destroy_buffer(&hit_buffer);
    return ran ? TraceResult::kTraced : TraceResult::kFailed;
}

bool scene_micromaps_on()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    return scene().installed && micromaps_on();
}

bool scene_micromap(rt::MeshId mesh, MicromapView* out)
{
    *out = MicromapView{};
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    Scene& made = scene();
    const auto found = made.meshes.find(mesh);
    if (!made.installed || !micromaps_on() || found == made.meshes.end() ||
        found->second.micromap.handle == VK_NULL_HANDLE || !finish_work(state)) {
        return false;
    }
    const MeshMicromap& micromap = found->second.micromap;
    out->level = micromap.level;
    out->triangles = micromap.count;
    out->material = micromap.key.material;
    out->mode = static_cast<uint32_t>(micromap.key.mode);
    return read_micromap_states(state, micromap, &out->words);
}

SceneStats scene_stats()
{
    const std::scoped_lock lock(backend().mutex);
    Scene& made = scene();
    count_bytes(made);
    return made.stats;
}

} // namespace render::vulkan
