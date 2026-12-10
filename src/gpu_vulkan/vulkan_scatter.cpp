// NOT ORIGINAL - decals and clutter: marks and small props over the level's surfaces (vulkan_scatter.h;
// docs/design/vulkan.md "Decals and clutter").
#include "gpu_vulkan/vulkan_scatter.h"
#include "gpu_vulkan/vulkan_surface_light.h"

#include "engine/gfx/wind.h"
#include "gpu_vulkan/vulkan_air.h"
#include "gpu_vulkan/vulkan_grass.h"
#include "gpu_vulkan/vulkan_light_window.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_restir_gi.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "engine/gfx/foliage_light.h"
#include "engine/gfx/graphics_options.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_material_table.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/scatter.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/glsl_compiler.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_formats.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_motion.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_pipelines.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "gpu_vulkan/vulkan_rt_reflections.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_snow.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

// The once-only reports' keys (Backend::reported).
constexpr uint64_t kReportTarget = 0x53435401U;
constexpr uint64_t kReportPipeline = 0x53435402U;
constexpr uint64_t kReportFirstDecals = 0x53435403U;
constexpr uint64_t kReportNoDepth = 0x53435404U;
constexpr uint64_t kReportUpload = 0x53435405U;
constexpr uint64_t kReportNoRoom = 0x53435406U;
constexpr uint64_t kReportFirstClutter = 0x53435407U;

constexpr uint32_t kGroupSize = 64;
constexpr VkShaderStageFlags kStages =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
constexpr uint32_t kBindingDecals = 0; // the decals' vertices (storage)
constexpr uint32_t kBindingItems = 1;  // the clutter's items (storage)
constexpr uint32_t kBindingLights = 2; // (round W2) the items' sun visibility and (round FOUNLIGHT) the light of their
                                       // place (storage: four uints an item - floats)
constexpr uint32_t kBindingMeshes = 3; // the clutter's meshes (storage)
constexpr uint32_t kBindingParams = 4; // the view's block (uniform, in the ring)
constexpr uint32_t kBindingAtlas = 5;  // the decals' atlas (sampled, mipmapped)
constexpr uint32_t kBindingLight = 6;  // (round W2) the light store round the camera (vulkan_light_window.h)
constexpr uint32_t kBindingDepth = 7;  // the depth (sampled)
constexpr uint32_t kBindingSnow = 8;   // (the decals') the snow's sky map (vulkan_snow.h SnowGround; else the atlas, unread)
constexpr uint32_t kBindingAir = 9;    // (round W - the clutter's) the air's window (vulkan_air.h)
constexpr uint32_t kBindingScene = 10; // (round W2) the TLAS (the clutter's sun rays)
constexpr uint32_t kBindingCount = 11;
constexpr float kSunReach = 1.0e5F;     // (units: a sun ray's length)
constexpr uint32_t kSunRayMask = 0x07U; // (what casts the sun's shadows)
constexpr std::size_t kLightBytes = 16;
constexpr uint32_t kLightUnknown = 0xFFFFFFFFU; // (an item's place light not known yet: its words a NaN's)
// (round FOUNLIGHT) how much of an item's place light a new reading of the radiance cache replaces (an exponential
// moving average - the cell's light is itself a running mean of ReSTIR GI's update paths)
constexpr float kPlaceLightBlend = 0.125F;
constexpr float kPlaceLift = 0.01F; // (units: the ground's cell looked up a hair above and below the root)
constexpr float kPi = 3.14159265358979F;
constexpr uint32_t kByte = 0xFFU;
constexpr double kWindClockWraps = 3600.0;
constexpr float kClipSpan = 2.0F;
constexpr double kBytesPerMegabyte = 1024.0 * 1024.0;
constexpr std::size_t kTexel = 4;
constexpr float kItemReach = 12.0F; // (a tile's box grown by this: its items' meshes)
constexpr VkFormat kWetFormat = VK_FORMAT_R8_UNORM;

std::string glsl_float(float value)
{
    std::string written = text::format("%.9g", static_cast<double>(value));
    if (written.find_first_of(".eEn") == std::string::npos) {
        written += ".0";
    }
    return written;
}

std::string constants_source()
{
    std::string out;
    const auto define = [&out](const char* name, float value) {
        out += "#define ";
        out += name;
        out += ' ';
        out += glsl_float(value);
        out += '\n';
    };
    define("DECAL_MATCH_SHARE", kDecalMatchShare);
    define("DECAL_MATCH_SLACK", kDecalMatchSlack);
    define("ATLAS_COLUMNS", static_cast<float>(scatter::kDecalVariants));
    define("ATLAS_ROWS", static_cast<float>(scatter::kDecalKinds));
    define("ATLAS_TEXELS", static_cast<float>(scatter::kDecalTile));
    define("LEAST_PIXELS", kClutterLeastPixels);
    define("SUN_REACH", kSunReach);
    out += "#define SUN_MASK " + std::to_string(kSunRayMask) + "u\n";
    // (round W2) the items' materials (rt_material_table.h)
    const auto define_rgb = [&out](const char* name, const rt::brdf::Rgb& value) {
        out += "#define ";
        out += name;
        out += " vec3(" + glsl_float(core::at(value, 0)) + ", " + glsl_float(core::at(value, 1)) + ", " +
               glsl_float(core::at(value, 2)) + ")\n";
    };
    const auto define_kind = [&](const char* prefix, rt::MaterialKind kind) {
        const std::string name = prefix;
        define_rgb((name + "_F0").c_str(), rt::material_f0(kind));
        define((name + "_ROUGHNESS").c_str(), rt::material_values(kind).roughness);
        define_rgb((name + "_THROUGH").c_str(), rt::material_transmittance(kind));
    };
    define_kind("LEAF", rt::MaterialKind::kLeaf);
    define_kind("DRY", rt::MaterialKind::kLeafDry);
    define_kind("PAPER", rt::MaterialKind::kPaper);
    define_kind("METAL", rt::MaterialKind::kMetal);
    define_kind("PAINT", rt::MaterialKind::kPainted);
    define_kind("GRAVEL", rt::MaterialKind::kGravel);
    define("PAPER_PASSES", rt::material_values(rt::MaterialKind::kPaper).light_transmission);
    define("GRAVEL_LOW", rt::material_values(rt::MaterialKind::kGravel).albedo[0]);
    define("GRAVEL_HIGH", rt::material_values(rt::MaterialKind::kGravel).albedo[1]);
    out += "#define MESH_VERTICES " + std::to_string(scatter::kMeshVertices) + "u\n";
    define("WET_ROW", static_cast<float>(scatter::DecalKind::kWet));
    // (round DB) each kind's layer (scatter.h decal_material): water or a pigment, its roughness and F0
    const auto kind_array = [&out](const char* name, auto value_of) {
        out += "const float ";
        out += name;
        out += "[" + std::to_string(scatter::kDecalKinds) + "] = float[](";
        for (std::size_t kind = 0; kind < scatter::kDecalKinds; ++kind) {
            out += (kind == 0 ? "" : ", ") + glsl_float(value_of(scatter::decal_material(static_cast<scatter::DecalKind>(kind))));
        }
        out += ");\n";
    };
    kind_array("DECAL_WATER", [](const scatter::DecalMaterial& m) { return m.layer == scatter::DecalLayer::kWater ? 1.0F : 0.0F; });
    kind_array("DECAL_ROUGHNESS", [](const scatter::DecalMaterial& m) { return m.roughness; });
    kind_array("DECAL_F0", [](const scatter::DecalMaterial& m) { return m.f0; });
    define("WIND_X", core::at(wind::kDirection, 0));
    define("WIND_Z", core::at(wind::kDirection, 1));
    define("WIND_GUST_SHARE", wind::gust_share());
    define("UNITS_PER_METRE", static_cast<float>(wind::kUnitsPerMetre));
    return out;
}

// What every stage shares: the view's block, the depth's linearisation.
constexpr const char* kCommon = R"(
layout(std140, set = 0, binding = 4) uniform Params {
    mat4 vp;               // D3D's row-vector matrix as stored: vp * v is its v x M
    mat4 vp_before;        // the frame before's, unjittered (the motion)
    vec4 camera;           // xyz; w: the wind's clock (seconds)
    vec4 lod;              // x: the clutter's range; y: the focal length (pixels); z, w: unused
    vec4 rect;             // the viewport: x, y, width, height (pixels)
    vec4 offsets;          // x, y: Direct3D 9's half pixel (1 / the size); z, w: the jitter (clip space)
    vec4 depth_projection; // P22, P32, P23, P33
    vec4 depth_map;        // x: the depth range's minimum; y: 1 / its span
    vec4 snow_map;         // (the snow over the decals - vulkan_snow.h SnowGround) x, y: the sky map's first cell's
                           // corner; z: a cell; w: the slack (0: no snow)
    vec4 snow_range;       // x: the heights' low; y: their span; z, w: the columns and rows
    vec4 wind;             // (round W) x: the wind near the ground in the open (m/s, wind.h)
    vec4 air;              // (round W) the air's window's origin (vulkan_air.h; w 1 with one)
    vec4 light_origin;     // (round W2) the light window's origin (vulkan_light_window.h; w 1 with one)
    vec4 light_fallback[3]; // (round W2) the probe without one (per channel c0, c1)
    vec4 sun_toward;       // (round W2) toward the sun or the moon; w 1 when it lights
    vec4 sun_light;        // (round W2) its light per unit of N.L (linear)
    uvec4 cache_ref;       // (round FOUNLIGHT) xy the radiance cache's address; z 1 when it is there this frame
    vec4 cache_place;      // ... xyz the camera its cells were keyed from; w the angle a cell spans
    vec4 place_light;      // ... x the frame's pre-exposure; y a new reading's share (kPlaceLightBlend)
} p;
layout(set = 0, binding = 9) uniform sampler2D u_air;
AIR_GLSL

const float TAU = 6.28318530718;

float linear_depth(float d)
{
    float ndc = (d - p.depth_map.x) * p.depth_map.y;
    float z = (p.depth_projection.y - ndc * p.depth_projection.w) / (ndc * p.depth_projection.z - p.depth_projection.x);
    float w = z * p.depth_projection.z + p.depth_projection.w;
    return abs(p.depth_projection.z) > 0.5 ? w : abs(z);
}

vec4 to_screen(vec3 position)
{
    vec4 clip = p.vp * vec4(position, 1.0);
    return vec4(clip.x + clip.w * p.offsets.x, -clip.y + clip.w * p.offsets.y, clip.z, clip.w);
}

vec3 finite_colour(vec3 c)
{
    return vec3(c.r >= 0.0 ? min(c.r, 64.0) : 0.0, c.g >= 0.0 ? min(c.g, 64.0) : 0.0, c.b >= 0.0 ? min(c.b, 64.0) : 0.0);
}
)";

// --- the decals ----------------------------------------------------------------------------------------------------

constexpr const char* kDecalVertexBody = R"(
layout(std430, set = 0, binding = 0) readonly buffer Decals { float decals[]; };
layout(set = 0, binding = 8) uniform sampler2D u_snow_sky;
layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out vec2 v_cell;
layout(location = 2) out float v_weight;
out gl_PerVertex { vec4 gl_Position; };

// The snow over a decal's corner (the sky map's cell there: its cover, when the corner is that cell's top face) - the
// mark lies under it.
float under_snow(vec3 position)
{
    if (p.snow_map.w <= 0.0) {
        return 0.0;
    }
    ivec2 c = ivec2(floor((position.xz - p.snow_map.xy) / p.snow_map.z));
    if (c.x < 0 || c.y < 0 || c.x >= int(p.snow_range.z) || c.y >= int(p.snow_range.w)) {
        return 0.0;
    }
    vec2 cell = texelFetch(u_snow_sky, c, 0).rg;
    float t = floor(cell.r * 65535.0 + 0.5);
    float top = p.snow_range.x + max(t - 1.0, 0.0) / 65534.0 * p.snow_range.y;
    return t < 0.5 || position.y + p.snow_map.w < top ? 0.0 : cell.g;
}

void main()
{
    uint at = uint(gl_VertexIndex) * 6u;
    vec3 position = vec3(decals[at], decals[at + 1u], decals[at + 2u]);
    uint packed = floatBitsToUint(decals[at + 5u]);
    float opacity = float((packed >> 8u) & 255u) / 255.0;
    // (no distance fade: a far decal is resolved by the atlas's mips, as any texture is)
    v_weight = opacity * (1.0 - under_snow(position));
    v_uv = vec2(decals[at + 3u], decals[at + 4u]);
    v_cell = vec2(float((packed >> 4u) & 3u), float(packed & 15u));
    // (round W) a wet patch is water the rain left: only where the rain reaches (the level's air transport's sky - none
    // indoors, under a roof)
    if (v_cell.y == WET_ROW) {
        v_weight *= air_sky(position + vec3(0.0, 8.0, 0.0));
    }
    gl_Position = to_screen(position);
}
)";

constexpr const char* kDecalFragmentBody = R"(
layout(set = 0, binding = 5) uniform sampler2D u_atlas;
#ifdef MULTISAMPLED
layout(set = 0, binding = 7) uniform sampler2DMS u_depth;
#else
layout(set = 0, binding = 7) uniform sampler2D u_depth;
#endif
layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in vec2 v_cell;
layout(location = 2) in float v_weight;
layout(location = 0) out vec4 o_colour;
#ifdef LAYER
layout(location = 1) out vec4 o_layer;
#define WET_LOCATION 2
#else
#define WET_LOCATION 1
#endif
#ifdef WET
layout(location = WET_LOCATION) out vec4 o_wet;
#endif

void main()
{
    // the texel read within the decal's own cell at the mip it is read from: kept half a texel of that mip inside the
    // cell's edge (a far decal's coarse mips never take a neighbour's texels), the derivatives the unclamped
    // coordinate's (before any discard: the quad's)
    const vec2 cells = vec2(ATLAS_COLUMNS, ATLAS_ROWS);
    vec2 whole = (v_cell + v_uv) / cells;
    vec2 ddx = dFdx(whole);
    vec2 ddy = dFdy(whole);
    float lod = textureQueryLod(u_atlas, whole).x;
    float edge = min(0.5 * exp2(max(lod, 0.0)) / ATLAS_TEXELS, 0.5);
    vec2 uv = (v_cell + clamp(v_uv, vec2(edge), vec2(1.0 - edge))) / cells;
    vec4 texel = textureGrad(u_atlas, uv, ddx, ddy);
    float own = linear_depth(gl_FragCoord.z);
    float scene = linear_depth(texelFetch(u_depth, ivec2(gl_FragCoord.xy), 0).r);
    if (!(abs(scene - own) <= own * DECAL_MATCH_SHARE + DECAL_MATCH_SLACK) || !(v_weight > 0.0)) {
        discard;
    }
    float amount = clamp(texel.a * v_weight, 0.0, 1.0);
    // (round F) the mark's multiply - display-referred - decoded: the frame is linear light
    vec3 multiply = linear_from_display(mix(vec3(1.0), clamp(texel.rgb, 0.0, 1.0), amount));
    // (a wet patch: its water is its coverage - the puddles' wet mask and the layer's water share alike)
    bool water = DECAL_WATER[int(v_cell.y)] > 0.5;
#ifdef LAYER
    // (round DB - the deferred decal, UE's DBuffer: what the surface's material becomes before it is lit -
    // albedo' = albedo x o_colour.a + o_colour.rgb; roughness' = roughness x o_layer.a + o_layer.r; F0' = F0 x o_layer.a +
    // o_layer.g - each mark blended over the last: src x 1 + dst x src alpha; vulkan_surface_light.h): a pigment's colour
    // by its coverage; water no colour of its own - the albedo darkened by the art's wet darkening (its luminance)
    int kind = int(v_cell.y);
    o_colour = water ? vec4(0.0, 0.0, 0.0, dot(multiply, vec3(0.2126, 0.7152, 0.0722)))
                     : vec4(linear_from_display(clamp(texel.rgb, 0.0, 1.0)) * amount, 1.0 - amount);
    o_layer = vec4(DECAL_ROUGHNESS[kind] * amount, DECAL_F0[kind] * amount, 0.0, 1.0 - amount);
#else
    o_colour = vec4(multiply, 1.0);
#endif
#ifdef WET
    o_wet = vec4(water ? amount : 0.0, 0.0, 0.0, 0.0);
#endif
}
)";

// --- the clutter ---------------------------------------------------------------------------------------------------

constexpr const char* kItemCommon = R"(
layout(std430, set = 0, binding = 1) readonly buffer Items { vec4 items[]; };
layout(std430, set = 0, binding = 2) LIGHTS_ACCESS buffer Lights { uvec4 lights[]; };

const uint KIND_LEAF = 0u;
const uint KIND_PAPER = 1u;
const uint KIND_CAN = 2u;
const uint KIND_WEED = 3u;
const uint KIND_PEBBLE = 4u;

// (vulkan_scatter.h clutter_drawn's twin)
bool drawn_at(float height, float d) { return d < p.lod.x && height * p.lod.y >= LEAST_PIXELS * d; }
)";

// (round W2) The sun's visibility: each chosen item's ray toward the sun or the moon from just above its root (ray
// tracing on; else seen). Nothing of the frame is read.
// (round FOUNLIGHT) And the light of the item's place: the whole light a white diffuser on the ground under it gets
// (E / pi - its bounce and the lights' own: the disc, the sky, the emitters, the lamps), read from ReSTIR GI's radiance
// cache at the item's root facing up (vulkan_light_list.h radiance_cache_read_glsl: SHaRC's query - the one lighting
// path's light where the world's update paths met that ground) and kept as a running mean (kPlaceLightBlend), in the
// global unit. Before, every item was lit by the open sky's probe wherever it lay (vulkan_light_window.h - since the light
// field went, round LD2): Foundry's paper and leaves under a roof took the whole sky's light, ~30 x the hall's, and
// showed as white specks on its floor. An item whose ground has no trusted cell yet keeps what it had (unknown: the
// open sky's probe and its traced sun, as before).
constexpr const char* kSunBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Range { uvec4 range; } pc; // first, count
#ifdef TRACED
layout(set = 0, binding = 10) uniform accelerationStructureEXT u_scene;
#endif

void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.range.y) {
        return;
    }
    uint index = pc.range.x + i;
    vec4 a = items[index * 2u];
    vec4 b = items[index * 2u + 1u];
    float seen = p.sun_toward.w > 0.5 ? 1.0 : 0.0;
    uvec4 kept = lights[index];
#ifdef TRACED
    if (seen > 0.0) {
        rayQueryEXT q;
        rayQueryInitializeEXT(q, u_scene, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT, SUN_MASK,
                              a.xyz + vec3(0.0, max(b.x, 1.0) * 0.5, 0.0), 0.0, p.sun_toward.xyz, SUN_REACH);
        while (rayQueryProceedEXT(q)) {
        }
        seen = rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
    }
    if (p.cache_ref.z != 0u) {
        // (the ground's cell: the root lies on it - a hair above it first, then a hair below, the cell's boundary
        // being where a flat floor often lies)
        vec3 up = vec3(0.0, 1.0, 0.0);
        vec3 bounce;
        vec3 direct;
        bool found = cache_lookup_whole(a.xyz + up * PLACE_LIFT, up, bounce, direct) ||
                     cache_lookup_whole(a.xyz - up * PLACE_LIFT, up, bounce, direct);
        if (found) {
            vec3 now = PLACE_PI * (bounce + direct);
            vec3 before = uintBitsToFloat(kept.yzw);
            vec3 place = isnan(before.r) ? now : mix(before, now, p.place_light.y);
            kept.yzw = floatBitsToUint(place);
        }
    }
#endif
    lights[index] = uvec4(floatBitsToUint(seen), kept.yzw);
}
)";

constexpr const char* kItemVertexBody = R"(
layout(std430, set = 0, binding = 3) readonly buffer Meshes { vec4 meshes[]; };
layout(location = 0) out vec3 v_colour;
#ifdef MOTION
layout(location = 1) out vec4 v_now;
layout(location = 2) out vec4 v_before;
#endif
out gl_PerVertex { vec4 gl_Position; };
layout(set = 0, binding = 6) uniform sampler2D u_light;
LIGHT_GLSL

// (the items' printed and dyed colours - their textures: display-referred, decoded to linear albedo where used)
vec3 own_colour(uint kind, float h, float part)
{
    if (kind == KIND_LEAF) {
        vec3 a = h < 0.25 ? vec3(0.55, 0.30, 0.08) : (h < 0.5 ? vec3(0.62, 0.48, 0.12)
                                                     : (h < 0.75 ? vec3(0.36, 0.22, 0.10) : vec3(0.32, 0.36, 0.12)));
        return a * (0.85 + 0.3 * fract(h * 7.0));
    }
    if (kind == KIND_PAPER) {
        return mix(vec3(0.82, 0.81, 0.77), vec3(0.72, 0.68, 0.58), fract(h * 3.0));
    }
    if (kind == KIND_CAN) {
        if (part < 0.5) {
            return vec3(0.6, 0.6, 0.62);
        }
        return h < 0.3 ? vec3(0.62, 0.08, 0.06) : (h < 0.55 ? vec3(0.1, 0.2, 0.55)
                                                  : (h < 0.8 ? vec3(0.1, 0.4, 0.15) : vec3(0.7, 0.7, 0.72)));
    }
    return mix(vec3(0.18, 0.34, 0.08), vec3(0.32, 0.42, 0.12), h); // a weed
}

void main()
{
    uint index = uint(gl_InstanceIndex);
    vec4 a = items[index * 2u];
    vec4 b = items[index * 2u + 1u];
    uint packed = floatBitsToUint(a.w);
    uint kind = (packed >> 8u) & 15u;
    float variant = float((packed >> 12u) & 15u) / 15.0;
    float turn = float((packed >> 16u) & 255u) / 256.0 * TAU;
    float h = float((packed >> 24u) & 255u) / 255.0;
    vec3 root = a.xyz;
    float seen = uintBitsToFloat(lights[index].x);
    float d = distance(root, p.camera.xyz);
    float scale = drawn_at(b.x, d) ? b.x : 0.0;
    uint vertex = min(kind, 4u) * MESH_VERTICES + uint(gl_VertexIndex);
    vec4 m = meshes[vertex * 2u];
    vec4 n = meshes[vertex * 2u + 1u];
    vec3 local = m.xyz;
    if (kind == KIND_PEBBLE) {
        local *= vec3(0.75 + 0.5 * variant, 0.7 + 0.6 * h, 0.75 + 0.5 * fract(variant * 5.3));
    }
    // its tilt (about its own x), then its turn (about y)
    float ct = cos(b.y);
    float st = sin(b.y);
    local = vec3(local.x, local.y * ct - local.z * st, local.y * st + local.z * ct);
    float c = cos(turn);
    float s = sin(turn);
    vec3 turned = vec3(local.x * c - local.z * s, local.y, local.x * s + local.z * c);
    vec3 position = root + turned * scale;
    if (kind == KIND_LEAF || kind == KIND_WEED) {
        // (round W) the one wind at the item (near the ground x the level's air here x its gusts, carried downwind at its
        // speed); a weed's stems and a leaf's raised edge bend as a grass blade of their size does (grass_wind_bend)
        float carried = p.wind.x * UNITS_PER_METRE;
        float along = dot(root.xz, vec2(WIND_X, WIND_Z));
        float u = p.wind.x * air_wind(root + vec3(0.0, scale, 0.0)) *
                  wind_gust(p.camera.w + h * 2.0 - (carried > 0.0 ? along / carried : 0.0));
        float bend = grass_wind_bend(max(scale, 1.0) / UNITS_PER_METRE, u);
        position.xz += vec2(WIND_X, WIND_Z) * (bend * scale * max(local.y, 0.0));
        position.y += kind == KIND_LEAF ? bend * scale * abs(local.x) * 0.5 : 0.0;
    }
    vec4 clip = p.vp * vec4(position, 1.0);
    gl_Position = scale > 0.0 ? vec4(clip.x + clip.w * p.offsets.x, -clip.y + clip.w * p.offsets.y, clip.z, clip.w)
                              : vec4(0.0);
    // (round W2) lit by the one light (engine/gfx/foliage_light.h): the item's material - a leaf a dried leaf, a weed a
    // living one, paper, a can's bare metal and printed label, a pebble the gravel's -, its normal turned as the mesh
    // is, the light store's probe at it, the sun with its traced visibility; a thin sheet passes light through
    vec3 normal = n.xyz;
    normal = vec3(normal.x, normal.y * ct - normal.z * st, normal.y * st + normal.z * ct);
    normal = vec3(normal.x * c - normal.z * s, normal.y, normal.x * s + normal.z * c);
    float normal_length = length(normal);
    normal = normal_length > 1.0e-6 ? normal / normal_length : vec3(0.0, 1.0, 0.0);
    vec3 to_eye = p.camera.xyz - position;
    float eye_length = length(to_eye);
    vec3 v = eye_length > 1.0e-6 ? to_eye / eye_length : vec3(0.0, 1.0, 0.0);
    if (dot(normal, v) < 0.0) {
        normal = -normal;
    }
    vec3 albedo = linear_from_display(own_colour(kind, h, n.w));
    vec3 f0 = PAINT_F0;
    float roughness = PAINT_ROUGHNESS;
    vec3 through = vec3(0.0);
    if (kind == KIND_LEAF) {
        f0 = DRY_F0;
        roughness = DRY_ROUGHNESS;
        through = DRY_THROUGH;
    } else if (kind == KIND_WEED) {
        f0 = LEAF_F0;
        roughness = LEAF_ROUGHNESS;
        through = LEAF_THROUGH;
    } else if (kind == KIND_PAPER) {
        f0 = PAPER_F0;
        roughness = PAPER_ROUGHNESS;
        through = vec3(PAPER_PASSES);
    } else if (kind == KIND_CAN && n.w < 0.5) {
        albedo = vec3(0.0);
        f0 = METAL_F0;
        roughness = METAL_ROUGHNESS;
    } else if (kind == KIND_PEBBLE) {
        albedo = vec3(mix(GRAVEL_LOW, GRAVEL_HIGH, h));
        f0 = GRAVEL_F0;
        roughness = GRAVEL_ROUGHNESS;
    }
    vec4 pr;
    vec4 pg;
    vec4 pb;
    window_probe(root + vec3(0.0, max(scale, 1.0) * 0.5, 0.0), pr, pg, pb);
    vec3 sun = p.sun_light.rgb * seen;
    // (round FOUNLIGHT) the light of its place where it is known (the radiance cache's at its ground - kSunBody): a
    // surface facing up gets it all, one facing down none (the open sky's probe's shape - E (1 + n.y) / 2), the frame's
    // unit; the sun's light is in it (the cache's direct light)
    vec3 place = uintBitsToFloat(lights[index].yzw);
    if (!isnan(place.r)) {
        vec3 half_light = 0.5 * place * p.place_light.x;
        pr = vec4(half_light.r, 0.0, half_light.r, 0.0);
        pg = vec4(half_light.g, 0.0, half_light.g, 0.0);
        pb = vec4(half_light.b, 0.0, half_light.b, 0.0);
        sun = vec3(0.0);
    }
    v_colour = finite_colour(sheet_radiance(brdf_material(albedo, f0, roughness), through, normal, v,
                                            probe_light(pr, pg, pb, normal), probe_light(pr, pg, pb, -normal),
                                            probe_light(pr, pg, pb, reflect(-v, normal)), p.sun_toward.xyz, sun));
#ifdef MOTION
    v_now = vec4(clip.xy - p.offsets.zw * clip.w, 0.0, clip.w);
    v_before = p.vp_before * vec4(position, 1.0);
#endif
}
)";

constexpr const char* kItemFragmentBody = R"(
layout(location = 0) in vec3 v_colour;
layout(location = 0) out vec4 o_colour;
#ifdef MOTION
layout(location = 1) in vec4 v_now;
layout(location = 2) in vec4 v_before;
layout(location = 1) out vec4 o_motion;
#endif

void main()
{
    o_colour = vec4(v_colour, 1.0);
#ifdef MOTION
    vec2 now = v_now.xy / v_now.w;
    vec2 before = v_before.w > 0.0 ? v_before.xy / v_before.w : now;
    o_motion = vec4((before - now) * vec2(0.5, -0.5), 0.0, 1.0);
#endif
}
)";

// The view's block, as the shaders' std140 block lays it out.
struct ParamsBlock {
    Float4x4 vp{};
    Float4x4 vp_before{};
    std::array<float, 4> camera{};
    std::array<float, 4> lod{};
    std::array<float, 4> rect{};
    std::array<float, 4> offsets{};
    std::array<float, 4> depth_projection{};
    std::array<float, 4> depth_map{};
    std::array<float, 4> snow_map{};
    std::array<float, 4> snow_range{};
    std::array<float, 4> wind{}; // (round W)
    std::array<float, 4> air{};
    std::array<float, 4> light_origin{};                  // (round W2)
    std::array<std::array<float, 4>, 3> light_fallback{}; // (round W2)
    std::array<float, 4> sun_toward{};                    // (round W2)
    std::array<float, 4> sun_light{};                     // (round W2)
    std::array<uint32_t, 4> cache_ref{};                  // (round FOUNLIGHT)
    std::array<float, 4> cache_place{};                   // (round FOUNLIGHT)
    std::array<float, 4> place_light{};                   // (round FOUNLIGHT)
};
constexpr std::size_t kParamsBytes = 432;
static_assert(sizeof(ParamsBlock) == kParamsBytes, "the shaders' Params block");

struct RangeConstants {
    std::array<uint32_t, 4> range{};
};

struct DrawPipeline {
    bool decals = false;
    bool layer = false; // (round DB) the decals as material layers: into a view's decals and layer inputs
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkFormat depth = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool motion = false;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

struct ScatterState {
    ScatterSettings settings;
    std::shared_ptr<const scatter::Scatter> scatter;  // given by render_pc (or the check)
    std::shared_ptr<const scatter::Scatter> uploaded; // the one in the buffers
    DeviceBuffer decal_vertices;
    DeviceBuffer items;
    DeviceBuffer lights;
    DeviceBuffer meshes;
    Image atlas;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkSampler nearest = VK_NULL_HANDLE;
    VkSampler linear = VK_NULL_HANDLE;
    std::array<VkPipeline, 2> gather{}; // (round W2: the sun rays) untraced, traced
    bool scene_binding = false;         // (the layout has the TLAS's binding: ray tracing on)
    VkShaderModule decal_vertex = VK_NULL_HANDLE;
    std::array<VkShaderModule, 2> decal_fragment{};     // single-sampled depth, multisampled
    VkShaderModule decal_fragment_wet = VK_NULL_HANDLE; // single-sampled, with the wet mask (WET)
    std::array<VkShaderModule, 2> decal_fragment_layer{}; // (round DB) single-sampled layers (LAYER): without, with WET
    Image wet;                                          // the puddles' wet mask (R8, the colour's size)
    uint64_t wet_serial = 0;                            // the frame it was drawn in ...
    std::array<uint32_t, 4> wet_rect{};                 // ... and for which viewport
    uint64_t wet_drawn = 0;
    std::array<VkShaderModule, 2> item_vertex{}; // without, with motion
    std::array<VkShaderModule, 2> item_fragment{};
    std::vector<DrawPipeline> draws;
    bool failed = false;
    uint64_t decal_passes = 0;
    uint64_t clutter_passes = 0;
    uint32_t last_vertices = 0;
    uint32_t last_items = 0;
};

ScatterState& scatter_state()
{
    static ScatterState state;
    return state;
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

class DecalListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kDecals; }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            record_decal_pass(state, view);
        }
    }
};

class ClutterListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kClutter; }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            record_clutter_pass(state, view);
        }
    }
};

DecalListener& decal_listener()
{
    static DecalListener instance;
    return instance;
}

ClutterListener& clutter_listener()
{
    static ClutterListener instance;
    return instance;
}

class ScatterSink final : public scatter::Sink {
public:
    [[nodiscard]] float wanted_decals() const override
    {
        const std::scoped_lock lock(backend().mutex);
        const ScatterSettings& settings = scatter_state().settings;
        return settings.decals ? settings.decal_density : 0.0F;
    }
    [[nodiscard]] float wanted_clutter() const override
    {
        const std::scoped_lock lock(backend().mutex);
        const ScatterSettings& settings = scatter_state().settings;
        return settings.clutter ? settings.clutter_density : 0.0F;
    }
    void set_scatter(std::shared_ptr<const scatter::Scatter> made) override
    {
        const std::scoped_lock lock(backend().mutex);
        scatter_state().scatter = std::move(made);
    }
};

ScatterSink& sink_instance()
{
    static ScatterSink instance;
    return instance;
}

} // namespace

// --- settings ----------------------------------------------------------------------------------------------------

void set_scatter_settings(const ScatterSettings& settings)
{
    ScatterSettings clean = settings;
    const auto finite_or = [](float value, float fallback, float low, float high) {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    };
    constexpr float kLeastDensity = 0.25F;
    constexpr float kMostDensity = 4.0F;
    clean.decal_density = finite_or(settings.decal_density, 1.0F, kLeastDensity, kMostDensity);
    clean.clutter_density = finite_or(settings.clutter_density, 1.0F, kLeastDensity, kMostDensity);
    {
        const std::scoped_lock lock(backend().mutex);
        ScatterState& own = scatter_state();
        own.settings = clean;
        if (!clean.decals && !clean.clutter) {
            own.scatter.reset(); // (the buffers go at the next pass or the shutdown)
        }
    }
    if (clean.decals) {
        rt::add_view_listener(&decal_listener());
    } else {
        rt::remove_view_listener(&decal_listener());
    }
    if (clean.clutter) {
        rt::add_view_listener(&clutter_listener());
    } else {
        rt::remove_view_listener(&clutter_listener());
    }
    scatter::set_sink(clean.decals || clean.clutter ? &sink_instance() : nullptr);
}

ScatterSettings scatter_settings()
{
    const std::scoped_lock lock(backend().mutex);
    return scatter_state().settings;
}

scatter::Sink& scatter_sink() { return sink_instance(); }

ScatterView scatter_view(const rt::ViewDrawn& view)
{
    ScatterView made;
    const auto& v = view.camera.view;
    const auto& projection = view.camera.projection;
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            float sum = 0.0F;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += core::at(core::at(v, row), k) * core::at(core::at(projection, k), column);
            }
            core::at(core::at(made.view_projection, row), column) = sum;
        }
    }
    made.camera = view.camera.position;
    made.range = clutter_range(graphics_options::get_pull().lod_distance_scale_);
    constexpr std::size_t kRowY = 1;
    made.focal_pixels = core::at(core::at(view.camera.projection, kRowY), kRowY) *
                        static_cast<float>(core::at(view.rect, 3)) * 0.5F;
    made.seconds = static_cast<float>(std::fmod(view.game_seconds, kWindClockWraps));
    made.wind = static_cast<float>(wind::speed_at_height(wind::kNearGround));
    return made;
}

float clutter_range(float lod_distance_scale)
{
    return graphics_options::get_scaled(kClutterLodDistance, lod_distance_scale);
}

bool clutter_drawn(float height, float distance, float range, float focal_pixels)
{
    return distance < range && height * focal_pixels >= kClutterLeastPixels * distance;
}

float decal_weight(const scatter::DecalVertex& vertex)
{
    constexpr uint32_t kOpacityShift = 8;
    return static_cast<float>((vertex.packed >> kOpacityShift) & kByte) / static_cast<float>(kByte);
}

std::vector<uint8_t> decal_atlas_mip(std::span<const uint8_t> texels, uint32_t width, uint32_t height, uint32_t level)
{
    constexpr std::size_t kAlpha = 3;
    const uint32_t step = 1U << level;
    const uint32_t down_w = std::max(1U, width >> level);
    const uint32_t down_h = std::max(1U, height >> level);
    std::vector<uint8_t> out(static_cast<std::size_t>(down_w) * down_h * kTexel);
    for (uint32_t row = 0; row < down_h; ++row) {
        for (uint32_t column = 0; column < down_w; ++column) {
            std::array<uint64_t, 3> weighted{}; // rgb x alpha
            uint64_t alpha = 0;
            uint64_t count = 0;
            for (uint32_t dy = 0; dy < step; ++dy) {
                for (uint32_t dx = 0; dx < step; ++dx) {
                    const uint32_t sx = std::min((column * step) + dx, width - 1);
                    const uint32_t sy = std::min((row * step) + dy, height - 1);
                    const std::size_t at = ((static_cast<std::size_t>(sy) * width) + sx) * kTexel;
                    const uint64_t a = core::at(texels, at + kAlpha);
                    alpha += a;
                    ++count;
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        core::at(weighted, channel) += core::at(texels, at + channel) * a;
                    }
                }
            }
            const std::size_t at = ((static_cast<std::size_t>(row) * down_w) + column) * kTexel;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                // (no alpha at all: the mark takes nothing - its colour is the untouched 1)
                core::at(out, at + channel) =
                    alpha == 0 ? static_cast<uint8_t>(kByte)
                               : static_cast<uint8_t>((core::at(weighted, channel) + (alpha / 2)) / alpha);
            }
            core::at(out, at + kAlpha) = static_cast<uint8_t>((alpha + (count / 2)) / count);
        }
    }
    return out;
}

namespace {

using Vec3 = std::array<float, 3>;

// The tile's box (grown by `out`) outside the view: every corner beyond one plane.
bool outside_view(const scatter::Tile& tile, const ScatterView& view, float out)
{
    const Vec3 low{core::at(tile.low, 0) - out, core::at(tile.low, 1) - out, core::at(tile.low, 2) - out};
    const Vec3 high{core::at(tile.high, 0) + out, core::at(tile.high, 1) + out, core::at(tile.high, 2) + out};
    constexpr std::size_t kPlanes = 6;
    std::array<std::size_t, kPlanes> beyond{};
    constexpr std::size_t kCorners = 8;
    for (std::size_t corner = 0; corner < kCorners; ++corner) {
        const Vec3 at{(corner & 1U) != 0 ? core::at(high, 0) : core::at(low, 0),
                      (corner & 2U) != 0 ? core::at(high, 1) : core::at(low, 1),
                      (corner & 4U) != 0 ? core::at(high, 2) : core::at(low, 2)};
        std::array<float, 4> clip{};
        for (std::size_t column = 0; column < 4; ++column) {
            const auto& matrix = view.view_projection;
            core::at(clip, column) = (core::at(at, 0) * core::at(core::at(matrix, 0), column)) +
                                     (core::at(at, 1) * core::at(core::at(matrix, 1), column)) +
                                     (core::at(at, 2) * core::at(core::at(matrix, 2), column)) +
                                     core::at(core::at(matrix, 3), column);
        }
        const float w = core::at(clip, 3);
        const std::array<bool, kPlanes> past{core::at(clip, 0) < -w, core::at(clip, 0) > w,    core::at(clip, 1) < -w,
                                             core::at(clip, 1) > w,  core::at(clip, 2) < 0.0F, core::at(clip, 2) > w};
        for (std::size_t plane = 0; plane < kPlanes; ++plane) {
            core::at(beyond, plane) += core::at(past, plane) ? 1U : 0U;
        }
    }
    return std::ranges::any_of(beyond, [](std::size_t count) { return count == kCorners; });
}

float distance_to_box(const scatter::Tile& tile, const Vec3& point)
{
    float sum = 0.0F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float nearest = std::clamp(core::at(point, axis), core::at(tile.low, axis), core::at(tile.high, axis));
        const float apart = core::at(point, axis) - nearest;
        sum += apart * apart;
    }
    return std::sqrt(sum);
}

void add_draw(std::vector<ScatterDraw>* draws, bool* last_whole, uint32_t first, uint32_t count, bool whole)
{
    if (*last_whole && !draws->empty() && draws->back().first + draws->back().count == first) {
        draws->back().count += count;
    } else {
        draws->push_back({.first = first, .count = count});
    }
    *last_whole = whole;
}

std::vector<ScatterDraw> clutter_draws_at(const scatter::Scatter& made, const ScatterView& view, uint32_t* items)
{
    std::vector<ScatterDraw> draws;
    *items = 0;
    bool last_whole = false;
    for (const scatter::Tile& tile : made.tiles) {
        const float closest = distance_to_box(tile, view.camera);
        const float tallest = core::at(tile.high, 1) - core::at(tile.low, 1);
        if (tile.item_count == 0 || closest >= view.range ||
            (view.focal_pixels > 0.0F && tallest * view.focal_pixels < kClutterLeastPixels * closest) ||
            outside_view(tile, view, kItemReach)) {
            last_whole = false;
            continue;
        }
        *items += tile.item_count;
        add_draw(&draws, &last_whole, tile.first_item, tile.item_count, true);
    }
    return draws;
}

} // namespace

std::vector<ScatterDraw> plan_decal_draws(const scatter::Scatter& made, const ScatterView& view, uint32_t* vertices)
{
    std::vector<ScatterDraw> draws;
    *vertices = 0;
    bool last_whole = false;
    for (const scatter::Tile& tile : made.tiles) {
        if (tile.vertex_count == 0 || outside_view(tile, view, 1.0F)) {
            last_whole = false;
            continue;
        }
        *vertices += tile.vertex_count;
        add_draw(&draws, &last_whole, tile.first_vertex, tile.vertex_count, true);
    }
    return draws;
}

std::vector<ScatterDraw> plan_clutter_draws(const scatter::Scatter& made, const ScatterView& view, uint32_t* items)
{
    return clutter_draws_at(made, view, items);
}

namespace {

// --- the pass's objects -----------------------------------------------------------------------------------------

VkShaderModule make_module(VkDevice device, RtShaderStage stage, const std::string& source, std::string* error)
{
    const CompiledShader compiled = compile_rt_glsl(stage, source);
    if (!compiled.ok) {
        *error = compiled.log;
        return VK_NULL_HANDLE;
    }
    const VkShaderModuleCreateInfo info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                        .pNext = nullptr,
                                        .flags = 0,
                                        .codeSize = compiled.spirv.size() * sizeof(uint32_t),
                                        .pCode = compiled.spirv.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS) {
        *error = "vkCreateShaderModule failed";
        return VK_NULL_HANDLE;
    }
    return module;
}

// (round FOUNLIGHT) The items' gather's reading of ReSTIR GI's radiance cache (vulkan_light_list.h
// radiance_cache_read_glsl, after rt_path.h's kPathGlsl), its buffer by the address in the view's block.
std::string place_light_source()
{
    std::string out = "layout(buffer_reference, buffer_reference_align = 16, std430) readonly buffer PlaceCache { uvec4 words[]; };\n"
                      "#define cache (PlaceCache(p.cache_ref.xy).words)\n"
                      "#define LL_EYE p.cache_place.xyz\n#define LL_CACHE_CELLS p.cache_place.w\n"
                      "#define LL_CACHE_ON (p.cache_ref.z != 0u)\n";
    out += "const uint CACHE_CAPACITY = " + std::to_string(kRadianceCacheCapacity) + "u;\n";
    out += "const uint CACHE_PROBES = " + std::to_string(kRadianceCacheProbes) + "u;\n";
    out += "const float CACHE_CELL_LEAST = " + glsl_float(kRadianceCacheCellLeast) + ";\n";
    out += "const float PLACE_LIFT = " + glsl_float(kPlaceLift) + ";\n";
    out += "const float PLACE_PI = " + glsl_float(kPi) + ";\n";
    out += rt::brdf::brdf_glsl(); // (kPathGlsl's prerequisite)
    out += rt::path::kPathGlsl;
    out += radiance_cache_read_glsl();
    return out;
}

std::string source_of(const char* body, bool items, bool writes_lights, const char* define)
{
    std::string source = "#version 460\n";
    if (define != nullptr) {
        source += "#define ";
        source += define;
        source += '\n';
        if (std::string(define) == "TRACED") {
            source += "#extension GL_EXT_ray_query : require\n";
            source += "#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n";
        }
    }
    source += writes_lights ? "#define LIGHTS_ACCESS\n" : "#define LIGHTS_ACCESS readonly\n";
    source += constants_source();
    source += rt::kDisplayTransferGlsl; // (round F: the frame is linear light)
    std::string common = kCommon;
    const std::size_t air = common.find("AIR_GLSL");
    common.replace(air, std::string("AIR_GLSL").size(),
                   air_map_glsl("u_air", "p.air") + grass_bend_glsl() + wind::wind_glsl());
    source += common;
    if (define != nullptr && std::string(define) == "TRACED") {
        source += place_light_source();
    }
    if (items) {
        source += kItemCommon;
    }
    std::string own_body = body;
    if (const std::size_t light = own_body.find("LIGHT_GLSL"); light != std::string::npos) {
        // (round W2) the light store's window, the one BRDF and the thin sheets' light (foliage_light.h)
        own_body.replace(light, std::string("LIGHT_GLSL").size(),
                         light_window_glsl("u_light", "p") + rt::brdf::brdf_glsl() + rt::foliage::kFoliageGlsl);
    }
    source += own_body;
    return source;
}

VkPipeline make_compute(VkDevice device, VkPipelineLayout layout, const std::string& source, std::string* error)
{
    const VkShaderModule module = make_module(device, RtShaderStage::kCompute, source, error);
    if (module == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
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
                                           .layout = layout,
                                           .basePipelineHandle = VK_NULL_HANDLE,
                                           .basePipelineIndex = 0};
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult made = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    if (made != VK_SUCCESS) {
        *error = "vkCreateComputePipelines failed";
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

bool make_layouts(Backend& state, std::string* error)
{
    ScatterState& own = scatter_state();
    const VkDevice device = state.context.device();
    own.scene_binding = state.context.ray_tracing_enabled();
    std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
    for (uint32_t binding = 0; binding < kBindingCount; ++binding) {
        VkDescriptorType type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (binding == kBindingParams) {
            type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        } else if (binding == kBindingAtlas || binding == kBindingLight || binding == kBindingDepth ||
                   binding == kBindingSnow || binding == kBindingAir) {
            type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        } else if (binding == kBindingScene) {
            // (round W2) the clutter's sun rays (ray tracing on; else a storage buffer never written - never read)
            type = own.scene_binding ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        core::at(bindings, binding) = {.binding = binding,
                                       .descriptorType = type,
                                       .descriptorCount = 1,
                                       .stageFlags = kStages,
                                       .pImmutableSamplers = nullptr};
    }
    const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                   .pNext = nullptr,
                                                   .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                   .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                   .pBindings = bindings.data()};
    VkSamplerCreateInfo nearest{};
    nearest.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    nearest.magFilter = VK_FILTER_NEAREST;
    nearest.minFilter = VK_FILTER_NEAREST;
    nearest.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    nearest.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    nearest.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    nearest.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    nearest.maxLod = 0.0F;
    VkSamplerCreateInfo linear = nearest;
    linear.magFilter = VK_FILTER_LINEAR;
    linear.minFilter = VK_FILTER_LINEAR;
    linear.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    linear.maxLod = static_cast<float>(std::bit_width(scatter::kDecalTile) - 1); // (a cell is one texel at the last)
    // (the decals lie on the ground, seen at grazing angles: filtered anisotropically as the game's textures are -
    // [Graphics] anisotropy, the device's most at most; off with it)
    const int anisotropy = graphics_options::device_anisotropy(
        graphics_options::get_pull().anisotropy, state.sampler_limits.anisotropy,
        static_cast<uint32_t>(state.sampler_limits.max_anisotropy));
    if (anisotropy >= 2) {
        linear.anisotropyEnable = VK_TRUE;
        linear.maxAnisotropy = static_cast<float>(anisotropy);
    }
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.set_layout) != VK_SUCCESS ||
        vkCreateSampler(device, &nearest, nullptr, &own.nearest) != VK_SUCCESS ||
        vkCreateSampler(device, &linear, nullptr, &own.linear) != VK_SUCCESS) {
        *error = "the descriptor layout or the samplers";
        return false;
    }
    const VkPushConstantRange constants{.stageFlags = kStages, .offset = 0, .size = sizeof(RangeConstants)};
    const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                 .pNext = nullptr,
                                                 .flags = 0,
                                                 .setLayoutCount = 1,
                                                 .pSetLayouts = &own.set_layout,
                                                 .pushConstantRangeCount = 1,
                                                 .pPushConstantRanges = &constants};
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.layout) != VK_SUCCESS) {
        own.layout = VK_NULL_HANDLE;
        *error = "the pipeline layout";
        return false;
    }
    return true;
}

// The layouts, the samplers, the compute pipelines and the draws' shader modules (once).
bool ensure_objects(Backend& state, std::string* error)
{
    ScatterState& own = scatter_state();
    if (core::at(own.item_fragment, 1) != VK_NULL_HANDLE) {
        return true;
    }
    const VkDevice device = state.context.device();
    if (own.layout == VK_NULL_HANDLE && !make_layouts(state, error)) {
        return false;
    }
    for (std::size_t variant = 0; variant < 2; ++variant) {
        const char* samples = variant == 1 ? "MULTISAMPLED" : nullptr;
        if (core::at(own.gather, variant) == VK_NULL_HANDLE && (variant == 0 || own.scene_binding)) {
            core::at(own.gather, variant) = make_compute(device, own.layout,
                                                         source_of(kSunBody, true, true, variant == 1 ? "TRACED" : nullptr),
                                                         error);
            if (core::at(own.gather, variant) == VK_NULL_HANDLE) {
                return false;
            }
        }
        if (core::at(own.decal_fragment, variant) == VK_NULL_HANDLE) {
            core::at(own.decal_fragment, variant) = make_module(
                device, RtShaderStage::kFragment, source_of(kDecalFragmentBody, false, false, samples), error);
            if (core::at(own.decal_fragment, variant) == VK_NULL_HANDLE) {
                return false;
            }
        }
    }
    if (own.decal_fragment_wet == VK_NULL_HANDLE) {
        own.decal_fragment_wet =
            make_module(device, RtShaderStage::kFragment, source_of(kDecalFragmentBody, false, false, "WET"), error);
        if (own.decal_fragment_wet == VK_NULL_HANDLE) {
            return false;
        }
    }
    for (std::size_t variant = 0; variant < 2; ++variant) { // (round DB: the layers, without and with the wet mask)
        if (core::at(own.decal_fragment_layer, variant) == VK_NULL_HANDLE) {
            core::at(own.decal_fragment_layer, variant) =
                make_module(device, RtShaderStage::kFragment,
                            source_of(kDecalFragmentBody, false, false, variant == 1 ? "LAYER\n#define WET" : "LAYER"), error);
            if (core::at(own.decal_fragment_layer, variant) == VK_NULL_HANDLE) {
                return false;
            }
        }
    }
    if (own.decal_vertex == VK_NULL_HANDLE) {
        own.decal_vertex =
            make_module(device, RtShaderStage::kVertex, source_of(kDecalVertexBody, false, false, nullptr), error);
        if (own.decal_vertex == VK_NULL_HANDLE) {
            return false;
        }
    }
    for (std::size_t variant = 0; variant < 2; ++variant) {
        const char* motion = variant == 1 ? "MOTION" : nullptr;
        if (core::at(own.item_vertex, variant) == VK_NULL_HANDLE) {
            core::at(own.item_vertex, variant) =
                make_module(device, RtShaderStage::kVertex, source_of(kItemVertexBody, true, false, motion), error);
        }
        if (core::at(own.item_fragment, variant) == VK_NULL_HANDLE) {
            core::at(own.item_fragment, variant) = make_module(
                device, RtShaderStage::kFragment, source_of(kItemFragmentBody, false, false, motion), error);
        }
        if (core::at(own.item_vertex, variant) == VK_NULL_HANDLE ||
            core::at(own.item_fragment, variant) == VK_NULL_HANDLE) {
            return false;
        }
    }
    return true;
}

// A draw's pipeline (made on first use). Decals: triangle lists, no depth attachment, the colour multiplied (its rgb;
// alpha kept). Clutter: triangle lists, no culling, the depth tested and written, the colour's rgb written (and the
// motion).
VkPipeline draw_pipeline(Backend& state, const DrawPipeline& wanted, std::string* error)
{
    ScatterState& own = scatter_state();
    for (const DrawPipeline& made : own.draws) {
        if (made.decals == wanted.decals && made.layer == wanted.layer && made.format == wanted.format &&
            made.depth == wanted.depth && made.samples == wanted.samples && made.motion == wanted.motion) {
            return made.pipeline;
        }
    }
    const bool multisampled = wanted.samples != VK_SAMPLE_COUNT_1_BIT;
    const std::size_t variant = wanted.motion ? 1 : 0;
    VkShaderModule fragment = core::at(own.item_fragment, variant);
    if (wanted.decals) {
        fragment = wanted.motion ? own.decal_fragment_wet : core::at(own.decal_fragment, multisampled ? 1 : 0);
        if (wanted.layer) {
            fragment = core::at(own.decal_fragment_layer, wanted.motion ? 1 : 0);
        }
    }
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .pNext = nullptr,
         .flags = 0,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = wanted.decals ? own.decal_vertex : core::at(own.item_vertex, variant),
         .pName = "main",
         .pSpecializationInfo = nullptr},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .pNext = nullptr,
         .flags = 0,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fragment,
         .pName = "main",
         .pSpecializationInfo = nullptr},
    }};
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0F;
    const VkPipelineMultisampleStateCreateInfo multisample{.sType =
                                                               VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                           .pNext = nullptr,
                                                           .flags = 0,
                                                           .rasterizationSamples = wanted.samples,
                                                           .sampleShadingEnable = VK_FALSE,
                                                           .minSampleShading = 0.0F,
                                                           .pSampleMask = nullptr,
                                                           .alphaToCoverageEnable = VK_FALSE,
                                                           .alphaToOneEnable = VK_FALSE};
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = wanted.decals ? VK_FALSE : VK_TRUE;
    depth.depthWriteEnable = wanted.decals ? VK_FALSE : VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    std::array<VkPipelineColorBlendAttachmentState, 3> blend{};
    core::at(blend, 0).colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    if (wanted.decals && !wanted.layer) {
        VkPipelineColorBlendAttachmentState& multiply = core::at(blend, 0);
        multiply.blendEnable = VK_TRUE;
        multiply.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        multiply.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        multiply.colorBlendOp = VK_BLEND_OP_ADD;
        multiply.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        multiply.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        multiply.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    core::at(blend, 1).colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    // (round DB) the layers: each mark over the last - DBuffer's blend, src x 1 + dst x src alpha (colour), dst x src
    // alpha (alpha): the base's weight a product, the layers' premultiplied values a sum over it
    const std::size_t wet_attachment = wanted.layer ? 2 : 1;
    if (wanted.layer) {
        for (std::size_t attachment = 0; attachment < 2; ++attachment) {
            VkPipelineColorBlendAttachmentState& over = core::at(blend, attachment);
            over.colorWriteMask =
                VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            over.blendEnable = VK_TRUE;
            over.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            over.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            over.colorBlendOp = VK_BLEND_OP_ADD;
            over.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            over.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            over.alphaBlendOp = VK_BLEND_OP_ADD;
        }
    }
    if (wanted.decals) {
        // (the wet mask: the most of any wet patch)
        VkPipelineColorBlendAttachmentState& most = core::at(blend, wet_attachment);
        most.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
        most.blendEnable = VK_TRUE;
        most.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        most.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        most.colorBlendOp = VK_BLEND_OP_MAX;
        most.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        most.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        most.alphaBlendOp = VK_BLEND_OP_MAX;
    }
    VkPipelineColorBlendStateCreateInfo blending{};
    blending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    const uint32_t attachments = (wanted.layer ? 2U : 1U) + (wanted.motion ? 1U : 0U);
    blending.attachmentCount = attachments;
    blending.pAttachments = blend.data();
    const std::array<VkDynamicState, 2> dynamic_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<uint32_t>(dynamic_states.size());
    dynamic.pDynamicStates = dynamic_states.data();
    std::array<VkFormat, 3> formats{wanted.format, wanted.decals ? kWetFormat : kMotionFormat, VK_FORMAT_UNDEFINED};
    if (wanted.layer) {
        formats = {wanted.format, wanted.format, kWetFormat}; // (the layer input: the decals input's format)
    }
    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = attachments;
    rendering.pColorAttachmentFormats = formats.data();
    rendering.depthAttachmentFormat = wanted.decals ? VK_FORMAT_UNDEFINED : wanted.depth;
    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = static_cast<uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blending;
    info.pDynamicState = &dynamic;
    info.layout = own.layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(state.context.device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
        *error = "vkCreateGraphicsPipelines failed";
        return VK_NULL_HANDLE;
    }
    DrawPipeline made = wanted;
    made.pipeline = pipeline;
    own.draws.push_back(made);
    return pipeline;
}

// The wet mask's image for a colour target's size (made again when it changes).
bool ensure_wet(Backend& state, const Image& colour)
{
    ScatterState& own = scatter_state();
    Image& wet = own.wet;
    if (wet.image != VK_NULL_HANDLE && wet.extent.width == colour.extent.width &&
        wet.extent.height == colour.extent.height) {
        return true;
    }
    retire_image(state, &wet);
    const ImageRequest request{.format = kWetFormat,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = colour.extent,
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // (the check reads it back)
                               .alpha_one = false};
    if (!state.memory.create_image(request, &wet)) {
        return false;
    }
    wet.resting = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    prepare_image(state, &wet);
    return true;
}

// The decals' atlas made and put on the device (once; its mips by halving, down to a cell a texel).
bool ensure_atlas(Backend& state)
{
    ScatterState& own = scatter_state();
    if (own.atlas.image != VK_NULL_HANDLE) {
        return true;
    }
    const auto levels = static_cast<uint32_t>(std::bit_width(scatter::kDecalTile));
    const ImageRequest request{.format = VK_FORMAT_R8G8B8A8_UNORM,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = {.width = scatter::kAtlasWidth, .height = scatter::kAtlasHeight},
                               .levels = levels,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               .alpha_one = false};
    if (!state.memory.create_image(request, &own.atlas)) {
        return false;
    }
    std::vector<uint8_t> all;
    std::vector<VkBufferImageCopy> regions;
    const std::vector<uint8_t> first = scatter::make_decal_atlas();
    std::vector<uint8_t> level = first;
    uint32_t width = scatter::kAtlasWidth;
    uint32_t height = scatter::kAtlasHeight;
    for (uint32_t index = 0; index < levels; ++index) {
        regions.push_back({.bufferOffset = all.size(),
                           .bufferRowLength = 0,
                           .bufferImageHeight = 0,
                           .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                .mipLevel = index,
                                                .baseArrayLayer = 0,
                                                .layerCount = 1},
                           .imageOffset = {.x = 0, .y = 0, .z = 0},
                           .imageExtent = {.width = width, .height = height, .depth = 1}});
        all.insert(all.end(), level.begin(), level.end());
        if (index + 1 < levels) {
            level = decal_atlas_mip(first, scatter::kAtlasWidth, scatter::kAtlasHeight, index + 1);
            width = std::max(1U, width / 2);
            height = std::max(1U, height / 2);
        }
    }
    const std::optional<RingSpan> staged = state.staging.copy(all, kTexel);
    if (!staged) {
        state.memory.destroy_image(&own.atlas);
        return false;
    }
    for (VkBufferImageCopy& region : regions) {
        region.bufferOffset += staged->offset;
    }
    VkCommandBuffer commands = state.frames.uploads();
    Memory::transition(commands, &own.atlas, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(commands, staged->buffer, own.atlas.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<uint32_t>(regions.size()), regions.data());
    Memory::transition(commands, &own.atlas, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    own.atlas.resting = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    get_log("vulkan: decals: the atlas made (%ux%u, %u levels, %.1f MB)", scatter::kAtlasWidth, scatter::kAtlasHeight,
            levels, static_cast<double>(all.size()) / kBytesPerMegabyte);
    return true;
}

// A buffer of `bytes` from memory into the device (the uploads), or false.
bool upload_buffer(Backend& state, std::span<const uint8_t> bytes, DeviceBuffer* buffer, bool readable)
{
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (readable) {
        usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    }
    if (!state.memory.create_buffer(bytes.size(), usage, BufferPlace::kDevice, buffer)) {
        return false;
    }
    const std::optional<RingSpan> staged = state.staging.copy(bytes, sizeof(float));
    if (!staged) {
        state.memory.destroy_buffer(buffer);
        return false;
    }
    const VkBufferCopy region{.srcOffset = staged->offset, .dstOffset = 0, .size = bytes.size()};
    vkCmdCopyBuffer(state.frames.uploads(), staged->buffer, buffer->buffer, 1, &region);
    return true;
}

template <typename T>
std::span<const uint8_t> bytes_of(const std::vector<T>& values)
{
    const void* const data = values.data();
    return {static_cast<const uint8_t*>(data), values.size() * sizeof(T)};
}

// The scatter's decal vertices and items into buffers of the device's, the items' lights cleared (none known) - once
// a scatter; the old buffers retired. The meshes once.
bool upload_scatter(Backend& state)
{
    ScatterState& own = scatter_state();
    if (own.uploaded == own.scatter) {
        return own.scatter != nullptr;
    }
    retire_buffer(state, &own.decal_vertices);
    retire_buffer(state, &own.items);
    retire_buffer(state, &own.lights);
    own.uploaded = own.scatter;
    if (own.scatter == nullptr) {
        return false;
    }
    const scatter::Scatter& made = *own.scatter;
    bool ok = true;
    if (own.meshes.buffer == VK_NULL_HANDLE) {
        ok = upload_buffer(state, bytes_of(scatter::make_meshes()), &own.meshes, false);
    }
    if (ok && !made.decal_vertices.empty()) {
        ok = upload_buffer(state, bytes_of(made.decal_vertices), &own.decal_vertices, false);
    }
    if (ok && !made.items.empty()) {
        ok = upload_buffer(state, bytes_of(made.items), &own.items, false) &&
             state.memory.create_buffer(made.items.size() * kLightBytes,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                        BufferPlace::kDevice, &own.lights);
        if (ok) {
            vkCmdFillBuffer(state.frames.uploads(), own.lights.buffer, 0, VK_WHOLE_SIZE, kLightUnknown);
        }
    }
    if (!ok) {
        if (first_report(state, kReportUpload)) {
            get_log("vulkan: scatter: the decals and clutter couldn't be put on the device - none");
        }
        state.memory.destroy_buffer(&own.decal_vertices);
        state.memory.destroy_buffer(&own.items);
        state.memory.destroy_buffer(&own.lights);
        own.uploaded.reset();
        own.scatter.reset();
        return false;
    }
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    vkCmdPipelineBarrier(state.frames.uploads(), VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 1, &written, 0,
                         nullptr, 0, nullptr);
    get_log("vulkan: scatter: %zu decals (%zu vertices) and %zu clutter items in %zu tiles on the device (%.1f MB)",
            made.decals.size(), made.decal_vertices.size(), made.items.size(), made.tiles.size(),
            static_cast<double>((made.decal_vertices.size() * sizeof(scatter::DecalVertex)) +
                                (made.items.size() * (sizeof(scatter::Item) + kLightBytes))) /
                kBytesPerMegabyte);
    return true;
}

Image* image_of_surface(Surface* surface)
{
    if (surface == nullptr) {
        return nullptr;
    }
    switch (surface->kind) {
    case SurfaceKind::kTextureLevel:
        return surface->level == 0 ? &surface->texture->image : nullptr;
    case SurfaceKind::kRenderTarget:
    case SurfaceKind::kDepth:
        return &surface->image;
    case SurfaceKind::kSystemMemory:
        break;
    }
    return nullptr;
}

std::array<uint32_t, 4> clip_rect(const std::array<uint32_t, 4>& rect, const Extent& extent)
{
    const uint32_t left = std::min(core::at(rect, 0), extent.width);
    const uint32_t top = std::min(core::at(rect, 1), extent.height);
    return {left, top, std::min(core::at(rect, 2), extent.width - left),
            std::min(core::at(rect, 3), extent.height - top)};
}

Float4x4 flat(const std::array<std::array<float, 4>, 4>& matrix)
{
    Float4x4 out{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            core::at(out, (row * 4) + column) = core::at(core::at(matrix, row), column);
        }
    }
    return out;
}

// What a view's pass works on.
struct ViewPlan {
    Image* colour = nullptr;
    Image* depth = nullptr;
    bool motion = false;
    std::array<uint32_t, 4> rect{};
    ScatterView shape;
    std::vector<ScatterDraw> draws;
    uint32_t count = 0;
    std::array<float, 4> air{}; // (round W) the air's window's origin
    SheetLighting light;        // (round W2) the light store round the camera and the direct light
};

ParamsBlock params_for(const Backend& state, const ViewPlan& plan, const rt::ViewDrawn& view)
{
    ParamsBlock block{};
    block.vp = flat(plan.shape.view_projection);
    block.vp_before = block.vp;
    const MotionVectors& motion = state.motion;
    if (plan.motion && motion.before.known) {
        block.vp_before = motion_multiply(motion.before.view, motion.before.projection);
    }
    block.camera = {core::at(plan.shape.camera, 0), core::at(plan.shape.camera, 1), core::at(plan.shape.camera, 2),
                    plan.shape.seconds};
    block.lod = {plan.shape.range, plan.shape.focal_pixels, 0.0F, 0.0F};
    block.rect = {static_cast<float>(core::at(plan.rect, 0)), static_cast<float>(core::at(plan.rect, 1)),
                  static_cast<float>(core::at(plan.rect, 2)), static_cast<float>(core::at(plan.rect, 3))};
    block.offsets = {core::at(plan.rect, 2) != 0 ? 1.0F / static_cast<float>(core::at(plan.rect, 2)) : 0.0F,
                     core::at(plan.rect, 3) != 0 ? 1.0F / static_cast<float>(core::at(plan.rect, 3)) : 0.0F,
                     plan.motion ? core::at(motion.jitter, 0) : 0.0F, plan.motion ? core::at(motion.jitter, 1) : 0.0F};
    constexpr std::size_t kRowZ = 2;
    constexpr std::size_t kRowW = 3;
    const auto& projection = view.camera.projection;
    block.depth_projection = {
        core::at(core::at(projection, kRowZ), kRowZ), core::at(core::at(projection, kRowW), kRowZ),
        core::at(core::at(projection, kRowZ), kRowW), core::at(core::at(projection, kRowW), kRowW)};
    const float span = core::at(view.depth_range, 1) - core::at(view.depth_range, 0);
    block.depth_map = {core::at(view.depth_range, 0), span > 0.0F ? 1.0F / span : 1.0F, 0.0F, 0.0F};
    block.wind = {plan.shape.wind, 0.0F, 0.0F, 0.0F};
    block.air = plan.air;
    block.light_origin = plan.light.origin;
    block.light_fallback = plan.light.fallback;
    block.sun_toward = plan.light.toward;
    block.sun_light = plan.light.sun;
    // (round FOUNLIGHT) ReSTIR GI's radiance cache this frame (the items' place light - kSunBody)
    FrameLightList list;
    if (restir_gi_frame_lights(state, &list) && list.cache != VK_NULL_HANDLE && list.cache_on) {
        const VkBufferDeviceAddressInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = list.cache};
        const VkDeviceAddress address = vkGetBufferDeviceAddress(state.context.device(), &info);
        constexpr uint32_t kLowWord = 0xFFFFFFFFU;
        constexpr uint32_t kWordBits = 32U;
        block.cache_ref = {static_cast<uint32_t>(address & kLowWord), static_cast<uint32_t>(address >> kWordBits), 1U, 0U};
        block.cache_place = {core::at(list.eye, 0), core::at(list.eye, 1), core::at(list.eye, 2), list.cache_cells};
    }
    block.place_light = {rt::frame_pre_exposure(), kPlaceLightBlend, 0.0F, 0.0F};
    return block;
}

std::optional<VkDescriptorBufferInfo> block_in_ring(Backend& state, const ParamsBlock& block)
{
    const void* const bytes = &block;
    const std::optional<RingSpan> span =
        state.ring.copy(std::span(static_cast<const uint8_t*>(bytes), sizeof(block)), state.uniform_alignment);
    if (!span) {
        return std::nullopt;
    }
    return VkDescriptorBufferInfo{.buffer = span->buffer, .offset = span->offset, .range = sizeof(block)};
}

// The bindings pushed for the decals' draw or the clutter's gather and draw.
void push_descriptors(VkCommandBuffer commands, VkPipelineBindPoint point, const VkDescriptorBufferInfo& params,
                      bool decals, const Image* depth, const VkDescriptorImageInfo* snow_sky = nullptr,
                      const VkDescriptorImageInfo* air = nullptr, const VkDescriptorImageInfo* light = nullptr,
                      VkAccelerationStructureKHR scene = VK_NULL_HANDLE)
{
    const ScatterState& own = scatter_state();
    const VkDescriptorBufferInfo decal_vertices{
        .buffer = own.decal_vertices.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo items{.buffer = own.items.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo lights{.buffer = own.lights.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo meshes{.buffer = own.meshes.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorImageInfo atlas{
        .sampler = own.linear, .imageView = own.atlas.view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo depth_info{.sampler = own.nearest,
                                           .imageView = depth != nullptr ? depth->view : VK_NULL_HANDLE,
                                           .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    std::vector<VkWriteDescriptorSet> writes;
    writes.reserve(kBindingCount);
    const auto add = [&](uint32_t binding, VkDescriptorType type, const VkDescriptorBufferInfo* buffer,
                         const VkDescriptorImageInfo* image) {
        VkWriteDescriptorSet& write = writes.emplace_back();
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = type;
        write.pBufferInfo = buffer;
        write.pImageInfo = image;
    };
    add(kBindingParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &params, nullptr);
    if (decals) {
        add(kBindingDecals, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &decal_vertices, nullptr);
        add(kBindingAtlas, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &atlas);
        add(kBindingSnow, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, snow_sky != nullptr ? snow_sky : &atlas);
        if (air != nullptr) {
            add(kBindingAir, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, air);
        }
    } else {
        add(kBindingItems, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &items, nullptr);
        add(kBindingLights, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &lights, nullptr);
        add(kBindingMeshes, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &meshes, nullptr);
        if (light != nullptr) {
            add(kBindingLight, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, light);
        }
        if (air != nullptr) {
            add(kBindingAir, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, air);
        }
    }
    if (depth != nullptr) {
        add(kBindingDepth, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &depth_info);
    }
    const VkWriteDescriptorSetAccelerationStructureKHR scene_info{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &scene};
    if (scene != VK_NULL_HANDLE && own.scene_binding) {
        add(kBindingScene, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, nullptr, nullptr);
        writes.back().pNext = &scene_info;
    }
    vkCmdPushDescriptorSetKHR(commands, point, own.layout, 0, static_cast<uint32_t>(writes.size()), writes.data());
}

void push_range(VkCommandBuffer commands, uint32_t first, uint32_t count)
{
    const RangeConstants constants{.range = {first, count, 0, 0}};
    vkCmdPushConstants(commands, scatter_state().layout, kStages, 0, sizeof(constants), &constants);
}

void memory_barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags written, VkPipelineStageFlags to,
                    VkAccessFlags read)
{
    const VkMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = written, .dstAccessMask = read};
    vkCmdPipelineBarrier(commands, from, to, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

// The depth moved to be read by `reader` (from what wrote it), or back to be drawn into (after `reader` read it).
void depth_barrier(VkCommandBuffer commands, Image* depth, bool to_read, VkPipelineStageFlags reader)
{
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkImageLayout layout =
        to_read ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkImageMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = to_read ? VkAccessFlags{VK_ACCESS_MEMORY_WRITE_BIT} : VkAccessFlags{0},
        .dstAccessMask = to_read ? VkAccessFlags{VK_ACCESS_SHADER_READ_BIT}
                                 : VkAccessFlags{VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
        .oldLayout = depth->layout,
        .newLayout = layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = depth->image,
        .subresourceRange =
            {.aspectMask = depth->aspect, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1},
    };
    vkCmdPipelineBarrier(commands, to_read ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : reader, to_read ? reader : tests, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
    depth->layout = layout;
}


// The view's targets and rectangle; false (logged once) when they can't take the pass.
bool plan_targets(Backend& state, const rt::ViewDrawn& view, ViewPlan* plan)
{
    Surface* const colour_surface = core::at(state.targets, 0);
    Image* const colour = image_of_surface(colour_surface);
    Image* const depth = image_of_surface(state.depth);
    if (colour == nullptr || colour->attachment_view == VK_NULL_HANDLE ||
        (colour->aspect & VK_IMAGE_ASPECT_COLOR_BIT) == 0 || (colour->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0 ||
        depth == nullptr || (depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) == 0 ||
        depth->attachment_view == VK_NULL_HANDLE || depth->samples != colour->samples) {
        if (first_report(state, kReportTarget)) {
            get_log("vulkan: scatter: a view drawn into targets that can't take it (no depth, or not readable) - none "
                    "there");
        }
        return false;
    }
    if ((depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0 || depth->view == VK_NULL_HANDLE) {
        if (first_report(state, kReportNoDepth)) {
            get_log("vulkan: scatter: the depth can't be read - no decals or clutter");
        }
        return false;
    }
    plan->colour = colour;
    plan->depth = depth;
    const Extent area{.width = std::min(colour->extent.width, depth->extent.width),
                      .height = std::min(colour->extent.height, depth->extent.height)};
    plan->rect = clip_rect(view.rect, area);
    if (core::at(plan->rect, 2) == 0 || core::at(plan->rect, 3) == 0) {
        return false;
    }
    plan->shape = scatter_view(view);
    return true;
}

void begin_rendering(VkCommandBuffer commands, Backend& state, const ViewPlan& plan, bool with_depth,
                     const rt::ViewDrawn& view, Image* wet = nullptr, Image* layer = nullptr)
{
    Image* const colour = plan.colour;
    Image* const depth = plan.depth;
    Memory::transition(commands, colour, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (with_depth && depth->layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        Memory::transition(commands, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    }
    std::array<VkRenderingAttachmentInfo, 3> colours{};
    VkRenderingAttachmentInfo& colour_info = core::at(colours, 0);
    colour_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour_info.imageView = colour->attachment_view;
    colour_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_info.resolveMode = VK_RESOLVE_MODE_NONE;
    colour_info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    colour_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    uint32_t count = 1;
    if (layer != nullptr) {
        // (round DB) the view's layer input beside its decals input (both begun by the per-surface lighting)
        Memory::transition(commands, layer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        core::at(colours, count) = colour_info;
        core::at(colours, count).imageView = layer->attachment_view;
        ++count;
    }
    if (wet != nullptr) {
        // (the puddles' wet mask: cleared over the viewport, then the most of any wet patch)
        Memory::transition(commands, wet, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo& wet_info = core::at(colours, count++);
        wet_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        wet_info.imageView = wet->attachment_view;
        wet_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        wet_info.resolveMode = VK_RESOLVE_MODE_NONE;
        wet_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        wet_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        wet_info.clearValue = {};
    } else if (plan.motion) {
        Image& image = state.motion.image;
        Memory::transition(commands, &image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo& motion_info = core::at(colours, count++);
        motion_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        motion_info.imageView = image.attachment_view;
        motion_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        motion_info.resolveMode = VK_RESOLVE_MODE_NONE;
        motion_info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        motion_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        image.used = state.frames.serial();
    }
    VkRenderingAttachmentInfo depth_info{};
    depth_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth_info.imageView = depth->attachment_view;
    depth_info.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_info.resolveMode = VK_RESOLVE_MODE_NONE;
    depth_info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkRect2D area{.offset = {.x = static_cast<int32_t>(core::at(plan.rect, 0)),
                                   .y = static_cast<int32_t>(core::at(plan.rect, 1))},
                        .extent = {.width = core::at(plan.rect, 2), .height = core::at(plan.rect, 3)}};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = area;
    info.layerCount = 1;
    info.colorAttachmentCount = count;
    info.pColorAttachments = colours.data();
    info.pDepthAttachment = with_depth ? &depth_info : nullptr;
    vkCmdBeginRendering(commands, &info);
    const VkViewport viewport{.x = static_cast<float>(area.offset.x),
                              .y = static_cast<float>(area.offset.y),
                              .width = static_cast<float>(area.extent.width),
                              .height = static_cast<float>(area.extent.height),
                              .minDepth = std::clamp(core::at(view.depth_range, 0), 0.0F, 1.0F),
                              .maxDepth = std::clamp(core::at(view.depth_range, 1), 0.0F, 1.0F)};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &area);
}

bool pipeline_for(Backend& state, const ViewPlan& plan, bool decals, VkPipeline* pipeline, bool layer = false)
{
    ScatterState& own = scatter_state();
    std::string error;
    *pipeline = ensure_objects(state, &error) ? draw_pipeline(state,
                                                              {.decals = decals,
                                                               .layer = layer,
                                                               .format = plan.colour->format,
                                                               .depth = plan.depth->format,
                                                               .samples = plan.colour->samples,
                                                               .motion = plan.motion},
                                                              &error)
                                              : VK_NULL_HANDLE;
    bool made = *pipeline != VK_NULL_HANDLE;
    if (made && decals) {
        made = ensure_atlas(state);
    }
    if (!made) {
        own.failed = true;
        if (first_report(state, kReportPipeline)) {
            get_log("vulkan: scatter: the pass couldn't be made (%s) - no decals or clutter",
                    error.empty() ? "its images" : error.c_str());
        }
    }
    return made;
}

bool params_in_ring(Backend& state, const ViewPlan& plan, const rt::ViewDrawn& view, VkDescriptorBufferInfo* out,
                    const SnowGround& snow = {})
{
    ParamsBlock block = params_for(state, plan, view);
    if (snow.on) {
        block.snow_map = snow.map;
        block.snow_range = snow.range;
    }
    const std::optional<VkDescriptorBufferInfo> params = block_in_ring(state, block);
    if (!params) {
        if (first_report(state, kReportNoRoom)) {
            get_log("vulkan: scatter: no room in the ring for the pass's block - skipped");
        }
        return false;
    }
    *out = *params;
    return true;
}

} // namespace

bool record_decal_pass(Backend& state, const rt::ViewDrawn& view)
{
    ScatterState& own = scatter_state();
    if (!own.settings.decals || own.failed || !upload_scatter(state) || own.scatter->decal_vertices.empty()) {
        return false;
    }
    ViewPlan plan;
    if (!plan_targets(state, view, &plan)) {
        return false;
    }
    // (round V, round DB - vulkan_surface_light.h: a view lit per surface - the marks laid as material layers into its
    // decals and layer inputs, the surface's material edited before its light; not over its lit colour)
    Image* layer = nullptr;
    if (const SurfaceInputs* const surface = surface_inputs(state);
        surface != nullptr && surface->decals != nullptr && surface->layer != nullptr) {
        plan.colour = surface->decals;
        layer = surface->layer;
    }
    plan.draws = plan_decal_draws(*own.scatter, plan.shape, &plan.count);
    update_air_map(state, view.camera.position); // (round W: wet patches only where the rain reaches)
    plan.air = air_map(state).origin;
    // (the puddles' wet mask, for the reflections: single-sampled targets, wet patches placed)
    plan.motion = rt_reflections_active(state) && plan.colour->samples == VK_SAMPLE_COUNT_1_BIT &&
                  core::at(own.scatter->decals_of, static_cast<std::size_t>(scatter::DecalKind::kWet)) > 0 &&
                  ensure_wet(state, *plan.colour);
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorBufferInfo params{};
    const SnowGround snow = snow_ground(state); // (NOT ORIGINAL - the snow over the marks: vulkan_snow.h)
    if (plan.draws.empty() || !pipeline_for(state, plan, true, &pipeline, layer != nullptr) ||
        !params_in_ring(state, plan, view, &params, snow)) {
        return false;
    }
    VkCommandBuffer commands = outside_pass(state);
    depth_barrier(commands, plan.depth, true, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    ViewPlan drawn = plan;
    drawn.motion = false; // (the second attachment is the wet mask's, not the motion's)
    begin_rendering(commands, state, drawn, false, view, plan.motion ? &own.wet : nullptr, layer);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorImageInfo air = air_map(state).image;
    push_descriptors(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, params, true, plan.depth, snow.on ? &snow.sky : nullptr, &air);
    for (const ScatterDraw& draw : plan.draws) {
        vkCmdDraw(commands, draw.count, 1, draw.first, 0);
    }
    vkCmdEndRendering(commands);
    depth_barrier(commands, plan.depth, false, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    const uint64_t serial = state.frames.serial();
    if (plan.motion) {
        Memory::transition(commands, &own.wet, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        // (the reflections' trace reads it in a compute pass)
        memory_barrier(commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        own.wet.used = serial;
        own.wet_serial = serial;
        own.wet_rect = view.rect;
        ++own.wet_drawn;
    }
    plan.colour->used = serial;
    if (layer != nullptr) {
        layer->used = serial;
    }
    plan.depth->used = serial;
    own.atlas.used = serial;
    state.bound = BoundState{};
    own.last_vertices = plan.count;
    ++own.decal_passes;
    if (first_report(state, kReportFirstDecals)) {
        get_log("vulkan: decals: the first pass (%ux%u, %u sample%s; %u vertices in %zu draws)", core::at(plan.rect, 2),
                core::at(plan.rect, 3), static_cast<unsigned>(plan.colour->samples),
                plan.colour->samples == VK_SAMPLE_COUNT_1_BIT ? "" : "s", plan.count, plan.draws.size());
    }
    return true;
}

bool record_clutter_pass(Backend& state, const rt::ViewDrawn& view)
{
    ScatterState& own = scatter_state();
    if (!own.settings.clutter || own.failed || !upload_scatter(state) || own.scatter->items.empty()) {
        return false;
    }
    ViewPlan plan;
    if (!plan_targets(state, view, &plan)) {
        return false;
    }
    plan.motion =
        motion_wanted(state, core::at(state.targets, 0), plan.colour) && state.motion.image.image != VK_NULL_HANDLE;
    plan.draws = plan_clutter_draws(*own.scatter, plan.shape, &plan.count);
    update_air_map(state, view.camera.position); // (round W: the level's air round the camera)
    plan.air = air_map(state).origin;
    plan.light = update_light_window(state, view.camera.position); // (round W2: the one light round the camera)
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorBufferInfo params{};
    if (plan.draws.empty() || !pipeline_for(state, plan, false, &pipeline) ||
        !params_in_ring(state, plan, view, &params)) {
        return false;
    }
    VkCommandBuffer commands = outside_pass(state);
    // the sun rays: the last pass's draws read the items' visibility, the last rays wrote it
    memory_barrier(commands, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                   VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                   VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    const SceneView scene = own.scene_binding ? current_scene(state) : SceneView{};
    const bool traced = scene.tlas != VK_NULL_HANDLE && scene.instances > 0 && core::at(own.gather, 1) != VK_NULL_HANDLE;
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, core::at(own.gather, traced ? 1 : 0));
    push_descriptors(commands, VK_PIPELINE_BIND_POINT_COMPUTE, params, false, nullptr, nullptr, nullptr, nullptr,
                     traced ? scene.tlas : VK_NULL_HANDLE);
    for (const ScatterDraw& draw : plan.draws) {
        push_range(commands, draw.first, draw.count);
        vkCmdDispatch(commands, (draw.count + kGroupSize - 1) / kGroupSize, 1, 1);
    }
    memory_barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    begin_rendering(commands, state, plan, true, view);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorImageInfo air = air_map(state).image;
    push_descriptors(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, params, false, nullptr, nullptr, &air, &plan.light.image);
    for (const ScatterDraw& draw : plan.draws) {
        vkCmdDraw(commands, scatter::kMeshVertices, draw.count, 0, draw.first);
    }
    vkCmdEndRendering(commands);
    const uint64_t serial = state.frames.serial();
    plan.colour->used = serial;
    plan.depth->used = serial;
    state.bound = BoundState{};
    own.last_items = plan.count;
    ++own.clutter_passes;
    if (first_report(state, kReportFirstClutter)) {
        get_log("vulkan: clutter: the first pass (%ux%u, %u sample%s%s; %u items in %zu draws)", core::at(plan.rect, 2),
                core::at(plan.rect, 3), static_cast<unsigned>(plan.colour->samples),
                plan.colour->samples == VK_SAMPLE_COUNT_1_BIT ? "" : "s", plan.motion ? ", motion" : "", plan.count,
                plan.draws.size());
    }
    return true;
}

uint64_t decal_passes() { return scatter_state().decal_passes; }

const Image* scatter_wet_mask(const Backend& state, const std::array<uint32_t, 4>& rect)
{
    const ScatterState& own = scatter_state();
    if (own.wet.image == VK_NULL_HANDLE || own.wet_serial == 0 || own.wet_serial != state.frames.serial() ||
        own.wet_rect != rect || !own.settings.decals) {
        return nullptr;
    }
    return &own.wet;
}

uint64_t wet_masks_drawn() { return scatter_state().wet_drawn; }

bool read_wet_mask(Backend& state, std::vector<uint8_t>* texels, uint32_t* width)
{
    ScatterState& own = scatter_state();
    texels->clear();
    if (own.wet.image == VK_NULL_HANDLE || !finish_work(state)) {
        return false;
    }
    *width = own.wet.extent.width;
    texels->resize(static_cast<std::size_t>(own.wet.extent.width) * own.wet.extent.height); // (one byte a texel)
    return state.memory.read_image_level(&own.wet, 0, texels);
}
uint64_t clutter_passes() { return scatter_state().clutter_passes; }
uint32_t decal_last_vertices() { return scatter_state().last_vertices; }
uint32_t clutter_last_items() { return scatter_state().last_items; }

void release_scatter(Backend& state)
{
    ScatterState& own = scatter_state();
    const VkDevice device = state.context.device();
    if (device != nullptr) {
        for (const DrawPipeline& made : own.draws) {
            vkDestroyPipeline(device, made.pipeline, nullptr);
        }
        for (VkPipeline pipeline : own.gather) {
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
            }
        }
        for (VkShaderModule module :
             {own.decal_vertex, core::at(own.decal_fragment, 0), core::at(own.decal_fragment, 1),
              own.decal_fragment_wet, core::at(own.decal_fragment_layer, 0), core::at(own.decal_fragment_layer, 1),
              core::at(own.item_vertex, 0), core::at(own.item_vertex, 1),
              core::at(own.item_fragment, 0), core::at(own.item_fragment, 1)}) {
            if (module != VK_NULL_HANDLE) {
                vkDestroyShaderModule(device, module, nullptr);
            }
        }
        if (own.layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, own.layout, nullptr);
        }
        if (own.set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.set_layout, nullptr);
        }
        for (VkSampler sampler : {own.nearest, own.linear}) {
            if (sampler != VK_NULL_HANDLE) {
                vkDestroySampler(device, sampler, nullptr);
            }
        }
    }
    if (state.memory.ready()) {
        state.memory.destroy_image(&own.atlas);
        state.memory.destroy_image(&own.wet);
        state.memory.destroy_buffer(&own.decal_vertices);
        state.memory.destroy_buffer(&own.items);
        state.memory.destroy_buffer(&own.lights);
        state.memory.destroy_buffer(&own.meshes);
    }
    own.draws.clear();
    own.gather = {};
    own.decal_vertex = VK_NULL_HANDLE;
    own.decal_fragment = {};
    own.decal_fragment_wet = VK_NULL_HANDLE;
    own.decal_fragment_layer = {};
    own.wet_serial = 0;
    own.item_vertex = {};
    own.item_fragment = {};
    own.layout = VK_NULL_HANDLE;
    own.set_layout = VK_NULL_HANDLE;
    own.nearest = VK_NULL_HANDLE;
    own.linear = VK_NULL_HANDLE;
    own.uploaded.reset();
    own.failed = false;
}

} // namespace render::vulkan
