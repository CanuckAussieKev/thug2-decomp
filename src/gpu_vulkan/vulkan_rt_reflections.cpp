// NOT ORIGINAL - ray-traced reflections (vulkan_rt_reflections.h; docs/design/vulkan.md, R5's reflections).
#include "gpu_vulkan/vulkan_rt_reflections.h"

#include <algorithm>
#include <bit>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_light_list.h"
#include "engine/gfx/rt_material_table.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_surface_class.h"
#include "gpu_vulkan/glsl_compiler.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_debug_view.h"
#include "gpu_vulkan/vulkan_formats.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_pass_profile.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "gpu_vulkan/vulkan_restir_gi.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_lights.h"
#include "gpu_vulkan/vulkan_rt_materials.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_rt_sky_pass.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "engine/gfx/rain.h"
#include "gpu_vulkan/vulkan_rain.h"
#include "gpu_vulkan/vulkan_scatter.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

// The once-only reports' keys (Backend::reported).
constexpr uint64_t kReportNoRayTracing = 0x52360001U;
constexpr uint64_t kReportNoScene = 0x52360002U;
constexpr uint64_t kReportTargets = 0x52360003U;
constexpr uint64_t kReportPipeline = 0x52360004U;
constexpr uint64_t kReportFirstPass = 0x52360005U;
constexpr uint64_t kReportImages = 0x52360006U;
constexpr uint64_t kReportNoMirrors = 0x52360007U;
constexpr uint64_t kReportNoMaterials = 0x52360008U;

// the rays a rough pixel traces - (round BUDGET2) one, drawn anew each frame (was 4 over a fixed disc: 2.9 -> 1.4 ms at
// 1707 x 960, BO at night - the shine's rough pixels most of it; under Ray Reconstruction one ray a pixel a frame, as
// 2026's path-traced games trace their reflections)
constexpr uint32_t kRoughRays = 1;
// (added for the surface reflections) the roughest surface-map texel that reflects (perceptual roughness; faded out from
// three quarters of it), a rough surface's cone per GGX alpha (radians)
constexpr float kSurfaceRoughest = kReflectionRoughest; // (round M: the surface shading's twin, vulkan_rt_reflections.h)
constexpr float kSurfaceConePerAlpha = 1.0F;
constexpr std::size_t kHitLamps = 32; // (round O) the lamps a reflection's hit takes, the view's most important first
constexpr float kSunReach = 20000.0F; // (round O) how far a hit's ray toward the sun looks (world units: the bounce's)
constexpr float kOffsetScale = 1.0F; // the reflection ray's start pushed off the surface by this much, growing with distance
constexpr uint32_t kGroupSide = 8;   // the trace pass's work groups: 8 x 8 pixels
constexpr uint32_t kSurfaceGroup = 64; // the check's trace: rays per work group
constexpr std::size_t kMatrixSide = 4;
constexpr std::size_t kMatrixFloats = kMatrixSide * kMatrixSide;
constexpr std::size_t kMaxLights = 4;   // directional lights the hits are lit by (objects)
constexpr double kSingular = 1e-300;    // a pivot this small: the matrix can't be inverted
constexpr VkDeviceSize kUniformAlignment = 256; // (at least any device's minUniformBufferOffsetAlignment)
constexpr std::size_t kViewSlots = 4;
constexpr uint32_t kMaterialSet = 1;

// The full-screen triangle (three vertices, no buffers).
constexpr const char* kVertexSource = R"(#version 460
void main()
{
    vec2 at = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Step 1. The pass's block: to_world (pixel x, pixel y, depth, 1) -> world (the target's pixels); camera: its position
// (w: the depth sample's offset from the pixel's centre, y); params: y the rays' length, z the start's offset scale, w
// the depth sample's offset (x) - x spare; rect: the viewport; extra: x the mask (the camera's ray), y the directional lights, z (round PG) the reflected rays' and their sun rays' mask;
// ambient: the ambient light (w: the angle a pixel spans, radians); then the directional lights (the way they travel).
constexpr const char* kTraceBody = R"(
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform accelerationStructureEXT u_scene;
#ifdef MULTISAMPLED
layout(set = 0, binding = 1) uniform sampler2DMS u_depth;
#else
layout(set = 0, binding = 1) uniform sampler2D u_depth;
#endif
layout(set = 0, binding = 2, rgba16f) uniform writeonly image2D o_out;
layout(set = 0, binding = 8, rgba16f) uniform writeonly image2D o_base;
layout(set = 0, binding = 3, std140) uniform Pass {
    mat4 to_world;
    vec4 camera;
    vec4 params;
    ivec4 rect;
    ivec4 extra;
    vec4 ambient;
    vec4 light_direction[4];
    vec4 light_colour[4];
    vec4 rays; // x the rays a rough pixel traces; (round W2) yzw the rain's rings' cell, layers, clock
    // (added by the sky) what a miss sees with rt_sky (vulkan_rt_sky_pass.h rt_sky_for_rays; the SKY variant only)
    mat4 sky_to_pixel;
    vec4 sky_sun;
    vec4 sky_low;
    vec4 sky_rect;
    // (added for the surface reflections) y the roughest map texel that reflects (kReflectionRoughest), z the cone's
    // half-angle per GGX alpha (the roughness squared); (round W2) x the rain's rings' life
    vec4 surface;
    // (round O) xyz toward the sun or the moon (rt_scene.h scene_sun); w its rays' reach (0: none - no direct light)
    vec4 sun;
    // (round LD2) its light per unit of N.L in the frame's unit (the lit world's - rt_cel.h CelWorld::sun - x the frame's
    // pre-exposure)
    vec4 sun_light;
    // (round O) the lamps the lamps pass lit this frame (vulkan_rt_lights.h rt_lamp_glsl - its most important first):
    // x their count; and their light's scale (x: rt_lights_strength x the lamps on)
    uvec4 lamp_count;
    vec4 lamp_scale;
    LightRecord lamps[HIT_LAMPS];
} pass;

const uint INSTANCE_OBJECT = 32u; // (rt::InstanceFlag kObject)
const uint CLASS_WATER = 1u;      // (rt::kReflectWater, kReflectGlass)
const uint CLASS_GLASS = 2u;
const uint CLASS_SURFACE = 3u;    // (rt::kReflectSurface: glossy by its surface map)
const uint CLASS_COAT = 4u;       // (rt::kReflectCoat: a shine mask's coat - round SHINE)
const uint MASK_PASS_CLEAR = 1u;  // (a mask pass's kind: rt::kMaskClear; kMaskOpaque 2)
const float MAX_CONE = 0.5;       // (a rough surface's cone at most, radians)
// (the apply's blur spans 3 x 3 pixels: a lobe narrower than three pixels' angle is traced as a mirror - one ray)
const float MIRROR_PIXELS = 3.0;

// (the one light model - engine/gfx/rt_brdf.h) How much of the environment round the mirror direction a surface of
// face-on reflectance `f0` and perceptual roughness `r` sends toward the eye seen at cosine `c`: brdf_specular_albedo,
// E - the split-sum directional albedo with its multiple-scattering compensation, the very share brdf_ambient weighs a
// surface's own environment estimate by (its diffuse gets 1 - E: reflection + diffuse never above 1). Fresnel takes it
// toward 1 at grazing angles; a rough lobe's masking keeps it below. xyz its colour (E over its largest channel - a
// metal's tint), w that largest channel.
vec4 specular_share(vec3 f0, float c, float r)
{
    vec3 e = brdf_specular_albedo(f0, max(c, 1.0e-4), r);
    float most = max(e.r, max(e.g, e.b));
    return vec4(most > 0.0 ? e / most : vec3(1.0), most);
}

vec3 world_at(ivec2 p, float d)
{
    vec4 w = pass.to_world * vec4(vec2(p) + vec2(pass.params.w, pass.camera.w), d, 1.0);
    return w.xyz / w.w;
}

// The triangle's corners in the world.
void world_corners(HitVertices v, mat4x3 to_world, out vec3 a, out vec3 b, out vec3 c)
{
    a = to_world * vec4(v.position[0], 1.0);
    b = to_world * vec4(v.position[1], 1.0);
    c = to_world * vec4(v.position[2], 1.0);
}

// The texture's level for a footprint `width` world units across on the triangle (its texels per world unit from its
// texture coordinates' area against its own).
float level_for(uint id, HitVertices v, vec3 a, vec3 b, vec3 c, float width)
{
    float world_area = length(cross(b - a, c - a));
    vec2 du = v.uv[1] - v.uv[0];
    vec2 dv = v.uv[2] - v.uv[0];
    float uv_area = abs(du.x * dv.y - du.y * dv.x);
    if (world_area <= 1e-12 || uv_area <= 1e-12 || width <= 0.0) {
        return 0.0;
    }
    ivec2 size = textureSize(sampler2D(material_textures[nonuniformEXT(material(id).texture_slot)], material_samplers[0]), 0);
    float texels = sqrt(uv_area * float(size.x) * float(size.y) / world_area);
    return max(0.0, log2(max(width * texels, 1e-6)));
}

// The share of a material's environment pass its later passes leave (rt::Material::mask_passes, render_pc/rt_record.cpp
// environment_share): for each mask pass k, its texel's alpha a at the hit - the texel's own, or times the vertex alpha
// doubled (at most 1), as the game's pixel shader takes a pass's alpha - as 1 - a (kMaskClear) or a (kMaskOpaque);
// each texture at the level for its own coordinates' footprint (`width`: a pixel's width at the hit).
float environment_mask(uint id, uint instance, uint primitive, HitVertices v, vec2 bary, vec3 a, vec3 b, vec3 c,
                       float width)
{
    Material m = material(id);
    float mask = 1.0;
    float vertex_alpha = (v.flags & GEOMETRY_COLOUR) != 0u ? hit_colour(v, bary).a * 2.0 : 1.0;
    float world_area = length(cross(b - a, c - a));
    for (uint k = 0u; k < 3u; ++k) {
        uint mode = m.mask_mode[k];
        uint kind = mode & 15u;
        if (kind == 0u) {
            continue;
        }
        uint set = (mode >> 4) & 15u;
        vec2 uv = hit_uv_set(instance, primitive, bary, set);
        vec2 uv0 = hit_uv_set(instance, primitive, vec2(0.0), set);
        vec2 du = hit_uv_set(instance, primitive, vec2(1.0, 0.0), set) - uv0;
        vec2 dv = hit_uv_set(instance, primitive, vec2(0.0, 1.0), set) - uv0;
        float uv_area = abs(du.x * dv.y - du.y * dv.x);
        float lod = 0.0;
        if (world_area > 1e-12 && uv_area > 1e-12 && width > 0.0) {
            ivec2 size = textureSize(sampler2D(material_textures[nonuniformEXT(m.mask_texture[k])],
                                               material_samplers[0]), 0);
            lod = max(0.0, log2(max(width * sqrt(uv_area * float(size.x) * float(size.y) / world_area), 1e-6)));
        }
        float alpha = material_mask_alpha(id, k, uv, lod);
        if ((mode & 256u) == 0u) {
            alpha = clamp(alpha * vertex_alpha, 0.0, 1.0);
        }
        mask *= kind == MASK_PASS_CLEAR ? 1.0 - alpha : alpha;
    }
    return mask;
}

// (round O - one light for everything) Whether the sun (or the moon) is seen from `point` - a ray toward it against the
// world and the objects, the cut-outs by their alpha (the shadow pass's test, one ray: the hit's own penumbra isn't
// resolved).
float sun_seen(vec3 point, vec3 n, float travelled)
{
    if (!(pass.sun.w > 0.0) || dot(n, pass.sun.xyz) <= 0.0) {
        return 0.0;
    }
    vec3 origin = point + n * (pass.params.z * (1.0 + travelled * 0.0005 + travelled * travelled * 6e-8));
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsTerminateOnFirstHitEXT, uint(pass.extra.z) & 0xFFu, origin, 0.0,
                          pass.sun.xyz, pass.sun.w);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
            HitVertices candidate;
            bool keep = true;
            if (hit_vertices(rayQueryGetIntersectionInstanceIdEXT(query, false),
                             rayQueryGetIntersectionPrimitiveIndexEXT(query, false), candidate)) {
                keep = material_alpha_passes_at(id, hit_uv(candidate, rayQueryGetIntersectionBarycentricsEXT(query, false)));
            }
            if (keep) {
                rayQueryConfirmIntersectionEXT(query);
            }
        }
    }
    return rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT ? 0.0 : 1.0;
}

vec3 lighting(vec3 n)
{
    vec3 light = pass.ambient.rgb;
    for (int i = 0; i < pass.extra.y && i < 4; ++i) {
        light += pass.light_colour[i].rgb * max(0.0, dot(n, -pass.light_direction[i].xyz));
    }
    return light;
}

// (round O) The lamps the lamps pass lights per pixel, on a hit of material `m` facing `n` seen from `v` (unshadowed: a
// hit traces the sun alone) - each a light from where it shines (rt_lamp_glsl's lamp_geometry gives its light x N.L;
// the model takes N.L itself). The store's per-vertex lamps are none meanwhile.
vec3 hit_lamps(BrdfMaterial m, vec3 point, vec3 n, vec3 v)
{
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < min(pass.lamp_count.x, uint(HIT_LAMPS)); ++i) {
        vec3 from;
        float g = lamp_geometry(pass.lamps[i], point, n, from);
        vec3 to = from - point;
        float facing = dot(n, normalize(to));
        if (g > 0.0 && facing > 1.0e-4) {
            sum += brdf_direct(m, n, v, normalize(to), pass.lamps[i].colour.rgb * (g / facing));
        }
    }
    return sum * pass.lamp_scale.x;
}

// (round M) A hit's material, as its own pixels' (ff_shaders.cpp surface_material): `albedo` the texel decoded; with a
// surface map, the record's F0 (the material table's, by the map's kind - MaterialRecord::f0) and the map's roughness
// at the hit (level 0: a reflection's hit is seen small and its highlight alone depends on it), the detail kind's
// where it replaces it; a metal (F0 above any dielectric's) reflects its albedo as its F0; without a map the table's
// painted surface (HIT_F0 / HIT_ROUGHNESS).
const float HIT_METAL_F0 = 0.2;
BrdfMaterial hit_material(uint id, HitVertices v, vec2 barycentrics, vec3 albedo)
{
    Material surface = material(id);
    if (!material_has_surface(id) || surface.f0 <= 0.0) {
        return brdf_material(albedo, vec3(HIT_F0), HIT_ROUGHNESS);
    }
    float r = clamp(material_surface_lod(id, hit_uv(v, barycentrics), 0.0).b, 0.0, 1.0);
    r = mix(r, surface.kind_roughness, surface.kind_roughness_weight);
    if (surface.f0 >= HIT_METAL_F0) {
        return brdf_material(vec3(0.0), albedo, r);
    }
    return brdf_material(albedo, vec3(surface.f0), r);
}

// (round O - one light for everything, the audit's M8 / D1) The light a reflection ray's hit shows, as the surface's own
// pixels show it, through round M's light model (engine/gfx/rt_brdf.h brdf_direct / brdf_ambient): `texel` its
// texture's colour x its material's (display-referred), `point` / `n` where and which way it faces, `v` toward the
// ray's start, `travelled` the path to it. Its material: the albedo the texel decoded and calibrated (round MATALB:
// material_albedo - no tint), F0 and roughness its material's (hit_material - round M's material table).
//  - the relit world: the light store at the hit - the sky and the bounce (word 0: its every-direction light, as the
//    ambient's diffuse and specular light), the sun's light x its visibility traced here, the lamps the store lights
//    per vertex (L x the albedo) and those the lamps pass lights per pixel (hit_lamps) - the lighting now, never the
//    bake's (at night a reflection shows the night);
//  - an object lit by the one light (render_pc/pc_lights.h - its record linear): its probe's light at the normal and its
//    key - the sun - x the visibility traced here, the lamps as above;
//  - else (a level keeping the original's look, an object lit by the game's lights): the game's colours, decoded.
vec3 hit_light(uint id, uint instance, uint primitive, vec2 barycentrics, HitVertices v, vec3 texel, vec3 point,
               vec3 n, vec3 to_eye, float travelled)
{
    bool object = (geometry_record(instance).instance_flags & INSTANCE_OBJECT) != 0u;
    float nv = max(dot(n, to_eye), 1.0e-4);
    vec3 emit;
    uint texels;
    bool hidden;
    if (!object && hit_store(instance, primitive, barycentrics, emit, texels, hidden)) {
        // (round LD2: a world surface with a light store - the sun by the light model x its visibility traced here, its
        // own emission (a lamp's lens or bulb seen in a reflection at its luminance), the lamps; nothing of the bake)
        vec3 albedo = material_albedo(id, linear_from_display(texel));
        BrdfMaterial m = hit_material(id, v, barycentrics, albedo);
        float seen = dot(n, pass.sun.xyz) > 0.0 ? sun_seen(point, n, travelled) : 0.0;
        vec3 sun = pass.sun.w > 0.0 ? brdf_direct(m, n, to_eye, pass.sun.xyz, pass.sun_light.rgb * seen) : vec3(0.0);
        return sun + linear_from_display(texel) * emit * GEOMETRY_LIGHT_EXPOSURE + hit_lamps(m, point, n, to_eye);
    }
    ObjectLight l;
    if (object && hit_object_light(instance, l) && l.linear) {
        BrdfMaterial m = hit_material(id, v, barycentrics, material_albedo(id, linear_from_display(texel)));
        vec3 around = object_light_with(l, n, 0.0); // (the probe's light at the normal: no key)
        float key_length = length(l.key_direction);
        vec3 toward = key_length > 1.0e-6 ? -l.key_direction / key_length : vec3(0.0, 1.0, 0.0);
        float seen = dot(n, toward) > 0.0 ? sun_seen(point, n, travelled) : 0.0;
        return brdf_ambient(m, nv, around, around) + brdf_direct(m, n, to_eye, toward, l.key * seen) +
               hit_lamps(m, point, n, to_eye);
    }
    vec3 colour = texel;
    if (object) {
        colour *= lighting(n);
    } else if ((v.flags & GEOMETRY_COLOUR) != 0u) {
        colour *= hit_colour(v, barycentrics).rgb * 2.0;
    }
    return linear_from_display(clamp(colour, 0.0, 1.0));
}

// The environment a surface shaded by the light model estimates for itself where the pass doesn't trace it (ff_shaders.cpp
// surface_finish's specular light): the light store's every-direction light at its triangle (the relit world), its probe
// at the normal (an object lit by the one light), the frame's ambient (objects lit by the game's lights) or its bake
// (the vertex colour doubled, decoded). The rays of an added reflection that miss everything (and see no sky) take it -
// the surface left its own estimate out for the traced one, so a miss must not leave a hole.
vec3 own_environment(uint instance, uint primitive, vec2 barycentrics, HitVertices v, vec3 n, bool object)
{
    vec3 emit;
    uint texels;
    bool hidden;
    if (!object && hit_store(instance, primitive, barycentrics, emit, texels, hidden)) {
        return vec3(0.0); // (round LD2: a store holds no environment - the indirect light is ReSTIR GI's)
    }
    ObjectLight l;
    if (object && hit_object_light(instance, l) && l.linear) {
        return object_light_with(l, n, 0.0);
    }
    if (object) {
        return linear_from_display(clamp(pass.ambient.rgb, 0.0, 1.0));
    }
    return (v.flags & GEOMETRY_COLOUR) != 0u ? linear_from_display(hit_colour(v, barycentrics).rgb * 2.0) : vec3(0.0);
}

// (round PERF4) What the reflection ray from `origin` along `direction` meets first (the cut-outs by their alpha): its
// material, instance, triangle, barycentrics, transform and distance; false where it meets nothing.
bool reflection_hit(vec3 origin, vec3 direction, out uint id, out uint instance, out uint primitive, out vec2 barycentrics,
                    out mat4x3 to_world, out float t)
{
    uint mask = uint(pass.extra.z) & 0xFFu; // (round PG: the reflected rays' mask - kReflectedRayMask)
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoneEXT, mask, origin, 0.0, direction, pass.params.y);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint candidate_id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
            HitVertices candidate;
            bool keep = true;
            if (hit_vertices(rayQueryGetIntersectionInstanceIdEXT(query, false),
                             rayQueryGetIntersectionPrimitiveIndexEXT(query, false), candidate)) {
                keep = material_alpha_passes_at(candidate_id,
                                                hit_uv(candidate, rayQueryGetIntersectionBarycentricsEXT(query, false)));
            }
            if (keep) {
                rayQueryConfirmIntersectionEXT(query);
            }
        }
    }
    id = 0u;
    instance = 0u;
    primitive = 0u;
    barycentrics = vec2(0.0);
    to_world = mat4x3(1.0);
    t = 0.0;
    if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionTriangleEXT) {
        return false;
    }
    id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
    instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
    primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
    barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, true);
    to_world = rayQueryGetIntersectionObjectToWorldEXT(query, true);
    t = rayQueryGetIntersectionTEXT(query, true);
    return true;
}

// What a ray from `origin` along `direction` meeting the triangle (`id`, `instance`, `primitive`) at `t` sees there
// (`travelled`: the path before `origin` - the footprint's), lit as the surface's own pixels are. `given`: the normal it
// is shaded with (the pixel's own surface: its mesh's smooth normal), or zero for the triangle's own, facing the ray.
// (Round PERF4) The one shading of a reflected ray's hit and of the painted glass's own colour - two inlined copies of
// list_hit_light and hit_light before (the pass's code and registers).
float reflection_cone = 0.0; // (round BUDGET2) the pixel's reflected rays' cone (half-angle, radians; 0 a mirror)
vec3 hit_shown(uint id, uint instance, uint primitive, vec2 barycentrics, mat4x3 to_world, vec3 origin, vec3 direction,
               float t, float travelled, vec3 given)
{
    HitVertices v;
    hit_vertices(instance, primitive, v);
    vec3 a, b, c;
    world_corners(v, to_world, a, b, c);
    vec3 n = given;
    if (!(dot(given, given) > 0.0)) {
        n = cross(b - a, c - a);
        n = length(n) > 0.0 ? normalize(n) : -direction;
        if (dot(n, direction) > 0.0) {
            n = -n;
        }
    }
    float width = pass.ambient.w * (travelled + t);
    // (round ALBEDO: one albedo definition) the surface's colour as every ray's hit_surface composes it (its passes - the
    // layers too - at their own coordinate sets, vulkan_rt_materials.h material_colour), the first pass at the ray's
    // footprint
    Material surface = material(id);
    vec2 uv = hit_uv_set(instance, primitive, barycentrics, surface.uv_set);
    vec2 layer_uv[3];
    for (uint k = 0u; k < 3u; ++k) {
        layer_uv[k] = (surface.layer_mode[k] & 255u) != 0u
                          ? hit_uv_set(instance, primitive, barycentrics, (surface.layer_mode[k] >> 8) & 15u)
                          : uv;
    }
    vec3 texel = material_colour_from(id, material_texel_lod(id, uv, level_for(id, v, a, b, c, width)), layer_uv,
                                      hit_colour(v, barycentrics).a).rgb;
#ifdef LIST_LIT
    // (round WF) a view ReSTIR GI lit: the hit lit by the same light list and radiance cache (list_hit_light) - (round FL)
    // the painted glass's own colour too, as the front layer lights the see-through surfaces, not the light store's
    vec3 listed;
    list_footprint = travelled > 0.0 ? reflection_cone * t : 0.0; // (round BUDGET2: a reflected ray's, not the camera's)
    if (list_hit_light(id, instance, primitive, barycentrics, to_world, direction, listed)) {
        return listed;
    }
#endif
    // (round O) the hit lit as its own pixels are - the light store's light now (hit_light)
    return hit_light(id, instance, primitive, barycentrics, v, texel, origin + direction * t, n, -direction, travelled + t);
}

// (round BUDGET2) an integer hash (the "lowbias32" of Chris Wellons 2018) - a rough pixel's ray each frame
uint reflection_hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

#ifdef LIST_LIT
// (round RR4) the view's primary surfaces (vulkan_restir_di.h: SHARED_ROWS rows a pixel, row-major in the view's
// rectangle), and an instance's ray mask (its TLAS record's)
layout(buffer_reference, buffer_reference_align = 16, scalar) readonly buffer PrimaryRows { vec4 rows[]; };
const float PRIMARY_TRACED = 1.0; // (kSharedPrimaryTraced: the albedo row's w)
uint shown_mask(uint i)
{
    ListInstanceWords w = ListInstanceWords(LIST_INSTANCE_ADDRESS);
    return floatBitsToUint(w.words[i * 16u + 12u]) >> 24;
}
#endif

void main()
{
    ivec2 local = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    float d = texelFetch(u_depth, p, 0).r;
    vec4 result = vec4(0.0);
    vec4 base_layer = vec4(0.0); // (the masked glass's own colour x its share, and the share)
    if (d < 1.0) {
        vec3 eye = pass.camera.xyz;
        vec3 here = world_at(p, d);
        float distance = length(here - eye);
        vec3 view = (here - eye) / max(distance, 1e-6);
        uint mask = uint(pass.extra.x) & 0xFFu;
        // the surface the pixel shows
#ifdef LIST_LIT
        // (round RR4 - vulkan_restir_di.h view_primary_surfaces) a view ReSTIR GI lit: the surface the view's primary
        // pass found there - its triangle, where it is one of the instances this pass reflects on (the mask's). Before, a
        // camera ray of this pass's own a pixel (the fourth find of the same surface), every triangle taken as opaque: a
        // surface seen through a cut-out's hole had no reflection (the ray stopped at the hole's triangle).
        PrimaryRows found = PrimaryRows(list.primary.xy);
        uint row = (uint(local.y) * uint(pass.rect.z) + uint(local.x)) * SHARED_ROWS;
        vec4 shown = found.rows[row + 6u];
        uint shown_instance = floatBitsToUint(shown.x);
        uint shown_primitive = floatBitsToUint(shown.y);
        vec2 shown_bary = shown.zw;
#define SHOWN_WORLD instance_transform(shown_instance)
        if (found.rows[row + 3u].w == PRIMARY_TRACED && (shown_mask(shown_instance) & mask) != 0u) {
            float t = length(found.rows[row].xyz - eye);
            uint id = uint(found.rows[row + 4u].w) - 1u;
#else
        rayQueryEXT query;
        rayQueryInitializeEXT(query, u_scene, gl_RayFlagsOpaqueEXT, mask, eye, 0.0, view, distance * 1.05 + 1.0);
        while (rayQueryProceedEXT(query)) {
        }
#define SHOWN_WORLD rayQueryGetIntersectionObjectToWorldEXT(query, true)
        if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
            float t = rayQueryGetIntersectionTEXT(query, true);
            uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
            uint shown_instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
            uint shown_primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
            vec2 shown_bary = rayQueryGetIntersectionBarycentricsEXT(query, true);
#endif
            float reflectivity = material(id).reflectivity;
            // (round BUDGET2) in a view ReSTIR GI lit, a surface shaded through its map takes its environment's specular
            // from GI (left_out 0 below: weight 0, no ray) - nothing to do for it, so nothing read for it either (its
            // triangle, mask, normals and texels were read for a weight of 0: most of the view's pixels)
            if (pass.surface.w > 0.5 && material(id).reflection_class == CLASS_SURFACE && material(id).reflection_mask == 0u) {
                reflectivity = 0.0;
            }
            // (round SHINE - rt_scene.h kReflectCoat) a shine mask's coat is the surface's own specular lobe (hit_surface_at
            // lays it on the material): in a view ReSTIR GI lit, GI's - no reflection here (without GI: the lacquer's,
            // in place, as the game's other shines). (Round U2 - render-unify.md U2) So is every in-place class's: glass
            // and water lay their material the same way (rt_surface_class.h in_place_material), and their reflection is
            // ReSTIR GI's specular sample denoised with the surface's virtual motion, on layer 0 and layer 1 alike.
            if (pass.surface.w > 0.5 && reflect_in_place_material(material(id).reflection_class) != REFLECT_IN_PLACE_NONE) {
                reflectivity = 0.0;
            }
            HitVertices v;
            if (abs(t - distance) <= 1.0 + 0.02 * distance && reflectivity > 0.0 &&
                hit_vertices(shown_instance, shown_primitive, v)) {
                vec3 a, b, c;
                world_corners(v, SHOWN_WORLD, a, b, c);
                vec3 n = cross(b - a, c - a);
                if (length(n) > 0.0) {
                    n = normalize(n);
                    if (dot(n, view) > 0.0) {
                        n = -n;
                    }
                    vec3 point = eye + view * t;
                    float offset = pass.params.z * (1.0 + t * 0.0005 + t * t * 6e-8);
                    Material surface = material(id);
                    // (the mask: where on its texture the surface reflects - the share of the environment pass the
                    // game's pixel shader leaves at the pixel's footprint: each mask pass's alpha, 1 - a or a)
                    vec2 bary = shown_bary;
                    uint hit_instance = shown_instance;
                    float mask = environment_mask(id, hit_instance,
                                                  shown_primitive, v, bary,
                                                  a, b, c, pass.ambient.w * t);
                    // (added for the smooth reflections) the mesh's own normals where it has them (the objects: the
                    // cars' low-poly bodies), interpolated - the reflection follows the shading, not each triangle;
                    // the triangle's own (n) keeps the ray off the surface
                    vec3 sn = n;
                    vec3 vertex_normal;
                    if (hit_normal(hit_instance, shown_primitive, bary,
                                   vertex_normal)) {
                        mat3 normal_to_world = transpose(inverse(mat3(SHOWN_WORLD)));
                        vec3 smooth_n = normal_to_world * vertex_normal;
                        float smooth_length = length(smooth_n);
                        if (smooth_length > 1e-12 && !any(isnan(smooth_n))) {
                            smooth_n /= smooth_length;
                            sn = dot(smooth_n, n) < 0.0 ? -smooth_n : smooth_n;
                        }
                    }
                    bool object = (geometry_record(hit_instance).instance_flags & INSTANCE_OBJECT) != 0u;
                    uint primitive = shown_primitive;
                    float cosine = clamp(-dot(view, sn), 0.0, 1.0);
                    float lod = level_for(id, v, a, b, c, pass.ambient.w * t);
                    // The surface's material - its reflection is weighed by the one light model's E for it
                    // (specular_share) - and how the reflection enters the pixel:
                    //  - a surface shaded by the light model through its surface map (CLASS_SURFACE: rt_pbr's maps - the
                    //    record's F0 the material table's for the map's kind, a metal's its texel's colour; the map's
                    //    roughness at the hit, the detail kind's where it replaces it): its own shading left its
                    //    environment's specular out where the texel is smoother than kReflectionRoughest (ff_shaders.cpp
                    //    surface_finish: smoothstep(0.75 x it, it, roughness) of it kept) - the traced reflection is ADDED,
                    //    E x the share left out; nothing of the drawn pixel is taken away (never twice);
                    //  - the game's own shine (an environment-mapped pass - water, glass and the rest: car paint, a
                    //    kerb's sheen - with no surface map): the drawn pixel holds the game's picture of the sky as the
                    //    surface's estimate of its environment, which can't be taken out of the colour - the reflection
                    //    REPLACES E of the pixel (colour x (1 - E) + reflection x E); its material the table's water,
                    //    glass or lacquer (rt_material_table.h).
                    //  The mask (the share of the environment pass the game's later passes leave) says where on the
                    //  surface that material is.
                    uint kind = surface.reflection_class;
                    bool painted = surface.reflection_mask != 0u; // (glass painted into its texture's clear texels)
                    // (puddles)
                    vec3 f0 = vec3(LACQUER_F0);
                    float r = LACQUER_ROUGHNESS;
                    bool adds = false;
                    float left_out = 1.0;
                    if (kind == CLASS_SURFACE) {
                        vec2 uv = hit_uv(v, bary);
                        r = clamp(material_surface_lod(id, uv, lod).b, 0.0, 1.0);
                        r = mix(r, surface.kind_roughness, surface.kind_roughness_weight); // (the kind's, rt_detail)
                        vec3 albedo = linear_from_display(clamp((material_texel_lod(id, uv, lod) * surface.colour).rgb,
                                                                0.0, 1.0));
                        f0 = surface.f0 >= HIT_METAL_F0 ? albedo : vec3(surface.f0);
                        adds = true;
                        left_out = 1.0 - smoothstep(0.75 * pass.surface.y, pass.surface.y, r);
                        if (pass.surface.w > 0.5) {
                            left_out = 0.0; // (ReSTIR GI's: its shading took the traced environment's specular)
                        }
                        mask = 1.0; // (the whole surface is the map's material: its shading left the estimate out everywhere)
                    } else if (kind == CLASS_WATER) {
                        f0 = vec3(WATER_F0);
                        r = WATER_ROUGHNESS;
                    } else if (kind == CLASS_GLASS) {
                        f0 = vec3(GLASS_F0);
                        r = GLASS_ROUGHNESS;
                    }
                    vec4 share = specular_share(f0, cosine, r);
                    float weight = share.w * left_out;
                    float painted_kept = 0.0;
                    if (painted) {
                        // The game drew its environment map there in place of the texture (its pixel shader's lerp by
                        // the alpha): the glass's own colour - the texel x the pass's colour, lit as its own pixels
                        // are (round O: hit_light - the light store's light now; the original's look its vertex colour
                        // doubled or the frame's lights) - is put back under the reflection: the pane shows (1 - E) of
                        // it, the reflection the rest; the environment map is kept only for what the rays miss (the base
                        // layer, premultiplied; linear light, as the frame). (Round PERF4: its light is the ray loop's
                        // step 0 below - hit_shown, the reflected hits' shading.)
                        painted_kept = mask * (1.0 - clamp(weight, 0.0, 1.0));
                    }
                    weight *= mask;
                    vec3 mirror = reflect(view, sn);
                    if (dot(mirror, n) <= 0.0) {
                        mirror = reflect(view, n); // (the smooth normal turned it into the surface: the triangle's)
                    }
                    // the lobe: its rays over a cone as wide as GGX's alpha (radians, at most MAX_CONE); one narrower
                    // than the apply's blur resolves is a mirror
                    float rough = min(brdf_alpha(r) * pass.surface.z, MAX_CONE);
                    if (rough <= MIRROR_PIXELS * pass.ambient.w) {
                        rough = 0.0;
                    }
                    reflection_cone = rough;
                    // (an added reflection's misses: the surface's own estimate - it left it out)
                    vec3 estimate = adds && weight > 0.0 ? own_environment(hit_instance, primitive, bary, v, sn, object)
                                                         : vec3(0.0);
                    vec4 seen = vec4(0.0);
                    mat4x3 surface_world = SHOWN_WORLD;
                    {
                        // a rough surface: rays spread over a cone round the mirror direction (a golden-angle disc of
                        // directions, turned by a quarter of its step in each pixel of a 2 x 2 block - the apply's
                        // 3 x 3 blur then sees four times the directions, with no noise), their hits averaged; the
                        // share that hit something scales the weight (the misses keep the game's environment map). A
                        // mirror: its one ray. (Round PERF3: one loop for both - one inlined copy of the reflected ray's
                        // shading, its light sample and its light ray in the shader, not two: its code 1.1 MB, 255
                        // registers. Round PERF4: the painted glass's own colour its step 0 - the same shading, once.)
                        // (nothing of it shows - weight 0: no ray)
                        vec3 across = normalize(abs(mirror.y) < 0.99 ? cross(mirror, vec3(0.0, 1.0, 0.0))
                                                                     : cross(mirror, vec3(1.0, 0.0, 0.0)));
                        vec3 up = cross(mirror, across);
                        uint rays = weight <= 0.0 ? 0u : (rough > 0.0 ? max(uint(pass.rays.x), 1u) : 1u);
                        float turn = 6.2831853 / float(rays) * (float((p.x & 1) + 2 * (p.y & 1)) / 4.0);
                        vec3 sum = vec3(0.0);
                        float hits = 0.0;
                        vec4 one = vec4(0.0);
                        for (uint ray_step = painted ? 0u : 1u; ray_step <= rays; ++ray_step) {
                            uint i = ray_step - 1u;
                            vec3 d = mirror;
                            if (ray_step > 0u && rough > 0.0) {
                                float radius = sqrt((float(i) + 0.5) / float(rays)) * rough;
                                float angle = float(i) * 2.39996323 + turn;
                                if (rays == 1u) {
                                    // (round BUDGET2) one ray a rough pixel: a point of the cone's disc drawn anew each
                                    // frame and pixel (the same distribution as the rays' stratified disc - its
                                    // expectation the same reflection), the apply's 3 x 3 blur and Ray Reconstruction's
                                    // history gathering the frames' directions
                                    uint seed = reflection_hash(uint(p.x) ^ reflection_hash(uint(p.y) ^
                                                                                            reflection_hash(uint(pass.extra.w))));
                                    radius = sqrt(float(seed & 0xFFFFu) / 65536.0) * rough;
                                    angle = float(seed >> 16) / 65536.0 * 6.2831853;
                                }
                                d = normalize(mirror + (across * cos(angle) + up * sin(angle)) * radius);
                                if (dot(d, n) <= 0.0) {
                                    d = mirror; // (below the surface: the mirror direction instead)
                                }
                            }
                            // step 0: the pixel's own surface, seen along the view (the camera ray's hit); the rest the
                            // reflected rays' hits
                            uint h_id = id;
                            uint h_instance = hit_instance;
                            uint h_primitive = primitive;
                            vec2 h_bary = bary;
                            mat4x3 h_world = surface_world;
                            float h_t = t;
                            vec3 from = eye;
                            vec3 along = view;
                            float before = 0.0;
                            vec3 given = sn;
                            bool met = true;
                            if (ray_step > 0u) {
                                from = point + n * offset;
                                along = d;
                                before = t;
                                given = vec3(0.0);
                                met = reflection_hit(from, d, h_id, h_instance, h_primitive, h_bary, h_world, h_t);
                            }
                            vec3 light = vec3(0.0);
                            if (met) {
                                light = hit_shown(h_id, h_instance, h_primitive, h_bary, h_world, from, along, h_t, before,
                                                  given);
                            }
                            if (ray_step == 0u) {
                                base_layer = vec4(light * painted_kept, painted_kept);
                                continue;
                            }
                            if (met) {
                                one = vec4(min(max(light, vec3(0.0)), vec3(65504.0)), 1.0);
                            } else {
#ifdef SKY
                                // (added by the sky) rt_sky: the miss sees the sky drawn - its atmosphere and clouds -
                                // as linear light, as the frame holds it (round F: nothing converted, nothing clamped)
                                vec3 sky = sky_for_ray(d, pass.sky_to_pixel, pass.sky_sun, pass.sky_low, pass.sky_rect);
                                one = vec4(min(max(sky, vec3(0.0)), vec3(65504.0)), 1.0);
#else
                                one = vec4(0.0);
#endif
                            }
                            if (adds && one.a == 0.0) {
                                one = vec4(estimate, 1.0);
                            }
                            sum += one.rgb * one.a;
                            hits += one.a;
                        }
                        if (rays == 0u) {
                            // (no ray)
                        } else if (rough <= 0.0) {
                            seen = one;
                        } else if (hits > 0.0) {
                            // (negative: a rough pixel - the apply pass blurs it with its rough neighbours)
                            seen = vec4(sum / hits, -(hits / float(rays)));
                        }
                    }
                    if (seen.a != 0.0) {
                        // (the reflection as the surface tints it - a metal's F0 colour; the weight E's largest channel)
                        result = vec4(seen.rgb * share.rgb, sign(seen.a) * clamp(abs(seen.a) * weight, 0.0, 1.0));
                        // (what of the drawn pixel the reflection takes the place of: nothing where it is added)
                        base_layer.a += adds ? 0.0 : abs(result.a);
                    }
                }
            }
        }
    }
    imageStore(o_out, local, result);
    imageStore(o_base, local, base_layer);
}
)";

// Step 2: premultiplied - base layer + reflection x weight + colour x (1 - the base's a): the base layer's rgb the masked
// glass's own colour, its a the share of the drawn pixel replaced (the glass's, and E of the game's shine - none where
// the reflection is added to a surface that left its own estimate out); the pixels with neither discarded.
constexpr const char* kApplyBody = R"(
layout(push_constant) uniform Apply { ivec4 rect; vec4 keep; } apply; // (round FA) keep.x: 0 in a debug view without it
layout(set = 0, binding = 4, rgba16f) uniform readonly image2D u_in;
layout(set = 0, binding = 8, rgba16f) uniform readonly image2D u_base;
layout(location = 0) out vec4 o_colour;

void main()
{
    ivec2 local = ivec2(gl_FragCoord.xy) - apply.rect.xy;
    if (any(lessThan(local, ivec2(0))) || any(greaterThanEqual(local, apply.rect.zw))) {
        discard;
    }
    vec4 reflection = imageLoad(u_in, local);
    vec4 base = imageLoad(u_base, local);
    if (!(abs(reflection.a) > 0.0) && !(base.a > 0.0)) {
        discard;
    }
    vec3 colour = reflection.rgb;
    if (reflection.a < 0.0) {
        // a rough pixel (its weight negative): its few rays' noise blurred with its rough neighbours' (a 3 x 3 tent,
        // each by its weight); a mirror pixel is taken as it is
        vec3 sum = vec3(0.0);
        float total = 0.0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                ivec2 q = clamp(local + ivec2(dx, dy), ivec2(0), apply.rect.zw - ivec2(1));
                vec4 other = imageLoad(u_in, q);
                if (other.a < 0.0) {
                    float k = float((2 - abs(dx)) * (2 - abs(dy))) * -other.a;
                    sum += other.rgb * k;
                    total += k;
                }
            }
        }
        colour = sum / total;
    }
    float weight = clamp(abs(reflection.a), 0.0, 1.0);
    // (round O: linear light - the reflection's radiance as it is, never held to 1)
    // (round RX: past the 16-bit range its largest finite value - rt_daylight.h kFrameHalfMost)
    // (round FA - the debug views: without the reflections, what they take the place of stays taken - their light none)
    o_colour = vec4(min((max(base.rgb, vec3(0.0)) + max(colour, vec3(0.0)) * weight) * apply.keep.x, vec3(65504.0)),
                    clamp(base.a, 0.0, 1.0));
}
)";

// The check's trace: each ray's hit and what the geometry table gives for it.
constexpr const char* kSurfaceBody = R"(
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) uniform accelerationStructureEXT u_scene;
struct Ray { vec4 origin_t_max; vec4 direction; uvec4 mask; };
struct Hit { vec4 position_t; vec4 colour; vec2 uv; vec2 barycentrics; uint instance; uint primitive; uint material;
             uint flags; };
layout(set = 0, binding = 5, scalar) readonly buffer Rays { Ray rays[]; };
layout(set = 0, binding = 6, scalar) writeonly buffer Hits { Hit hits[]; };
layout(push_constant) uniform Count { uint count; } given;

void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= given.count) {
        return;
    }
    Ray ray = rays[i];
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsOpaqueEXT, ray.mask.x & 0xFFu, ray.origin_t_max.xyz, 0.0,
                          ray.direction.xyz, ray.origin_t_max.w);
    while (rayQueryProceedEXT(query)) {
    }
    Hit hit;
    hit.position_t = vec4(0.0);
    hit.colour = vec4(0.0);
    hit.uv = vec2(0.0);
    hit.barycentrics = vec2(0.0);
    hit.instance = 0u;
    hit.primitive = 0u;
    hit.material = 0u;
    hit.flags = 0u;
    if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
        hit.instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
        hit.primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
        hit.material = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
        hit.barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, true);
        HitVertices v;
        bool live = hit_vertices(hit.instance, hit.primitive, v);
        hit.flags = 0x80000000u | (live ? 0x40000000u : 0u) | v.flags;
        mat4x3 to_world = rayQueryGetIntersectionObjectToWorldEXT(query, true);
        vec2 b = hit.barycentrics;
        vec3 object = v.position[0] * (1.0 - b.x - b.y) + v.position[1] * b.x + v.position[2] * b.y;
        hit.position_t = vec4(to_world * vec4(object, 1.0), rayQueryGetIntersectionTEXT(query, true));
        hit.uv = hit_uv(v, b);
        hit.colour = hit_colour(v, b);
    }
    hits[i] = hit;
}
)";

constexpr uint32_t kSurfaceHitFlag = 0x80000000U;
constexpr uint32_t kSurfaceLiveFlag = 0x40000000U;
constexpr uint32_t kGeometryFlagMask = 0xFFFFU;

struct PackedSurfaceRay {
    std::array<float, 4> origin_t_max{};
    std::array<float, 4> direction{};
    std::array<uint32_t, 4> mask{};
};
struct PackedSurfaceHit {
    std::array<float, 4> position_t{};
    std::array<float, 4> colour{};
    std::array<float, 2> uv{};
    std::array<float, 2> barycentrics{};
    uint32_t instance = 0;
    uint32_t primitive = 0;
    uint32_t material = 0;
    uint32_t flags = 0;
};
constexpr std::size_t kPackedSurfaceHitBytes = 64;
static_assert(sizeof(PackedSurfaceHit) == kPackedSurfaceHitBytes, "the shader's Hit (scalar layout)");

// (round O) A lamp as rt_lamp_glsl's LightRecord lays it out.
struct HitLamp {
    std::array<float, 4> at{};
    std::array<float, 4> colour{};
    std::array<float, 4> more{};
    std::array<float, 4> shape{};
};

// The trace pass's block (std140), as the shader lays it out.
struct TraceBlock {
    std::array<float, kMatrixFloats> to_world{}; // column-major (GLSL's mat4)
    std::array<float, 4> camera{};
    std::array<float, 4> params{};
    std::array<int32_t, 4> rect{};
    std::array<int32_t, 4> extra{};
    std::array<float, 4> ambient{};
    std::array<std::array<float, 4>, kMaxLights> light_direction{};
    std::array<std::array<float, 4>, kMaxLights> light_colour{};
    std::array<float, 4> rays{};
    // (added by the sky)
    std::array<float, kMatrixFloats> sky_to_pixel{};
    std::array<float, 4> sky_sun{};
    std::array<float, 4> sky_low{};
    std::array<float, 4> sky_rect{};
    std::array<float, 4> surface{}; // (added for the surface reflections)
    std::array<float, 4> sun{};     // (round O) toward the sun, w its rays' reach (0: none)
    std::array<float, 4> sun_light{}; // (round LD2) its light per N.L, the frame's unit
    std::array<uint32_t, 4> lamp_count{}; // (round O) the hits' lamps (rt_lamp_glsl's records)
    std::array<float, 4> lamp_scale{};
    std::array<HitLamp, kHitLamps> lamps{};
};
constexpr std::size_t kTraceBlockBytes = 480 + (64 * kHitLamps);
static_assert(sizeof(TraceBlock) == kTraceBlockBytes, "the shader's Pass block (std140)");

// The bindings of set 0 (push descriptors): 0 the scene, 1 the depth, 2 the reflection written, 3 the pass's block,
// 4 the reflection read (the apply), 5 / 6 the check's rays and hits, 7 the geometry table; set 1: the material table.
constexpr uint32_t kBindingScene = 0;
constexpr uint32_t kBindingDepth = 1;
constexpr uint32_t kBindingOut = 2;
constexpr uint32_t kBindingBlock = 3;
constexpr uint32_t kBindingIn = 4;
constexpr uint32_t kBindingRays = 5;
constexpr uint32_t kBindingHits = 6;
constexpr uint32_t kBindingGeometry = 7;
constexpr uint32_t kBindingBase = 8; // (added for the glass) the base layer: written by the trace, read by the apply
// (added by the sky) 9 - 12: what the misses see with rt_sky (vulkan_rt_sky_pass.h rt_sky_rays_glsl): the sky-view table
// and the transmittance (samplers), the clouds' light and info (storage images)
constexpr uint32_t kBindingSky = 9;
constexpr uint32_t kBindingSkyCloudLight = kBindingSky + 2;
constexpr uint32_t kBindingSkyCloudInfo = kBindingSky + 3;
constexpr uint32_t kBindingWet = 13; // (added by the decals) the puddles' wet mask (vulkan_scatter.h), WET only
// (round WF) 14 - 21: the light list and the radiance cache (vulkan_light_list.h FrameLightList - the alias table, the
// emitters, the lamps, the instances' first triangles, the triangles' slots, the sky's grid and its alias, the cache),
// 22 their block (ListBlock) - the LIST variants only
constexpr uint32_t kBindingList = 14;
constexpr uint32_t kListBuffers = 8;
constexpr uint32_t kBindingListBlock = kBindingList + kListBuffers;
constexpr uint32_t kBindingCount = kBindingListBlock + 1;

// (round WF) The list's block (std140).
struct ListBlock {
    std::array<uint32_t, 4> counts{};
    std::array<uint32_t, 4> instances{};
    std::array<float, 4> sun{};
    std::array<float, 4> sun_radiance{};
    std::array<float, 4> sky{};
    std::array<float, 4> eye{};
    std::array<float, 4> cache_cells{};
    std::array<uint32_t, 4> pool{}; // (round SK) FrameLightList::pool - the local lights resampled as GI's
    std::array<uint32_t, 4> grid{}; // (round DO) FrameLightList::grid - inside the light grid, its cells' picks
    std::array<uint32_t, 4> primary{}; // (round RR4) the view's primary surfaces' address
};
static_assert(sizeof(ListBlock) == 10 * 16, "the shader's ListBlock (std140)");

constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr uint32_t kPushBytes = 32; // the apply's rect and (round FA) its keep, the check's count
// (round FA) A list-lit hit's local lights: RIS over this many of the frame's pool (GI's secondary vertices take 8 and
// their reservoirs' reuse; this pass's one sample is the picture's). Round DO: 64 left ~1 speck a frame during a pan.
constexpr uint32_t kListHitCandidates = 24;

using Matrix = std::array<std::array<double, kMatrixSide>, kMatrixSide>;

// A pipeline for a colour format and sample count (the apply pass).
struct ApplyPipeline {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

// A viewport's image.
struct ViewSlot {
    std::array<uint32_t, 4> rect{};
    Extent target;
    Image reflection;
    Image base; // (added for the glass) masked glass's own colour, premultiplied by its share (kBindingBase)
    bool fresh = true; // made, not moved to GENERAL yet
    uint64_t last_use = 0;
};

struct ReflectionState {
    RtReflectionSettings settings;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;     // set 0 + the material table's set 1
    VkPipelineLayout surface_layout = VK_NULL_HANDLE; // set 0 only (the check's trace)
    VkDescriptorSetLayout material_layout = VK_NULL_HANDLE; // the table's when `layout` was made
    VkSampler sampler = VK_NULL_HANDLE;
    VkShaderModule vertex = VK_NULL_HANDLE;
    std::array<VkPipeline, 4> trace{}; // single-sampled depth, multisampled; then the same with the sky (SKY)
    std::array<VkPipeline, 2> trace_wet{}; // (added by the decals) single-sampled, without and with the sky (on first use)
    // (round WF) the same lit by the light list (a view ReSTIR GI lit): the trace's 4, then the puddles' 2 (on first use)
    std::array<VkPipeline, 6> trace_listed{};
    bool listed_failed = false;
    std::string listed_error;
    VkPipeline surface = VK_NULL_HANDLE;
    std::vector<ApplyPipeline> applies;
    std::vector<std::unique_ptr<ViewSlot>> slots;
    bool standard_samples = false;
    bool failed = false;
    bool wet_failed = false; // (added by the decals) the puddles' trace couldn't be made
    std::string wet_error;   // ... and why
    uint64_t passes = 0;
    uint64_t without_mirrors = 0;
    uint64_t uses = 0;
};

ReflectionState& reflections()
{
    static ReflectionState state;
    return state;
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

// The listener rt_scene tells when a view's opaque world is drawn.
class ReflectionListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kReflections; }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            record_rt_reflection_pass(state, view);
        }
    }
};

ReflectionListener& listener()
{
    static ReflectionListener instance;
    return instance;
}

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

// (round WF - path tracing, stage 7) The hits of a view ReSTIR GI lit, lit as GI's own secondary vertices are: the full
// light list (the disc, the sky's grid, the emitting triangles, the lamps - by power; vulkan_light_list.h light_sample_glsl,
// one light, one ray), the radiance cache's bounce (every further bounce - NVIDIA's SHaRC) and the surface's own emission
// (a lamp seen in a mirror: one owner - the emitter's light reaches the eye along this path alone). The surface is
// hit_surface's - the path tracer's (its material, normals, emission). The light store's sky K, bounce B and the lamps
// pass's lit set are not read on this path: glass, water and the game's shine (the in-place classes - what the prepass
// doesn't light) reflect the light everything else is lit by.
constexpr const char* kListGlsl = R"(
#define LIST_LIT
struct LightEntry {
    float threshold;
    uint alias;
    float pdf;
    uint payload;
};
layout(std430, set = 0, binding = 14) readonly buffer Lights { LightEntry light_entries[]; };
layout(std430, set = 0, binding = 15) readonly buffer Emitters {
    uint emitter_count;
    uint emitter_spare;
    uint emitter_unused;
    uint emitter_pad;
    uvec4 emitter_entries[];
};
layout(std430, set = 0, binding = 16) readonly buffer Lamps { LightRecord lamps[]; };
layout(std430, set = 0, binding = 17) readonly buffer Membership { uint membership[]; };
layout(std430, set = 0, binding = 18) readonly buffer Slots { uint slots[]; };
layout(std430, set = 0, binding = 19) readonly buffer SkyCells { vec4 sky_cells[]; };
layout(std430, set = 0, binding = 20) readonly buffer SkyAlias { uvec2 sky_alias[]; };
layout(std430, set = 0, binding = 21) readonly buffer Cache { uvec4 cache[]; };
layout(std140, set = 0, binding = 22) uniform ListBlock {
    uvec4 counts;    // x the table's entries, z the frame, w 1: the cache is read
    uvec4 instances; // xy the TLAS instances' device address, z their count
    vec4 sun;        // toward the disc, w the cosine of its radius
    vec4 sun_radiance;
    vec4 sky;        // x 1 / the sky grid's luminance integral
    vec4 eye;        // xyz the camera the cache is keyed from, w the frame's pre-exposure
    vec4 cache_cells; // x the angle a cache cell spans
    uvec4 pool;       // (round SK) the local lights' presampled pool (light_pool_reader_glsl): address, on, share
    uvec4 grid;       // (round DO) the light grid's picks (light_grid_reader_glsl): address, on
    uvec4 primary;    // (round RR4) xy the view's primary surfaces' address (vulkan_restir_di.h view_primary_surfaces)
} list;
#define LIST_INSTANCE_ADDRESS list.instances.xy
#define LIST_INSTANCES list.instances.z
#define LL_COUNT list.counts.x
#define LL_SUN list.sun
#define LL_SUN_RADIANCE list.sun_radiance
#define LL_SKY_DIST list.sky.x
#define LL_REACH 1.0e6
#define LL_CACHE
#define LL_EYE list.eye.xyz
#define LL_CACHE_CELLS list.cache_cells.x
#define LL_CACHE_ON (list.counts.w != 0u)
)";
constexpr const char* kListHitGlsl = R"(
const uint LIST_RAYS = 7u; // (world, objects, alpha-tested: GI's light rays)
// (round BUDGET2) The reflected ray's footprint at its hit (its length x its cone's half-angle; 0: a mirror's, the camera's):
// where it covers a radiance cache cell with trusted light (vulkan_light_list.h cache_lookup_whole), the hit takes the
// cell's whole light - SHaRC's path ending, as ReSTIR GI's secondary vertices do - not a light sample of its own.
float list_footprint = 0.0;
bool list_hit_light(uint id, uint instance, uint primitive, vec2 barycentrics, mat4x3 to_world, vec3 dir, out vec3 lit)
{
    lit = vec3(0.0);
    HitSurface h;
    if (!hit_surface(instance, primitive, id, barycentrics, to_world, dir, h) || h.hidden) {
        return false;
    }
    vec3 v = -dir;
    vec3 ng = h.normal;
    vec3 n = dot(h.shading_normal, v) > 0.0 ? h.shading_normal : ng;
    // (round DO: each ray's own sequence - a rough pixel's rays all started the same one: the same candidates at each hit)
    uint rng = path_sequence_start(gl_GlobalInvocationID.x, gl_GlobalInvocationID.y, list.counts.z,
                                   0x57F1C0DEu ^ path_pcg(floatBitsToUint(dir.x) ^ path_pcg(floatBitsToUint(dir.y))));
    vec3 reflectance = brdf_ambient(h.material, dot(n, v), vec3(1.0), vec3(1.0));
    vec3 cached;
    vec3 cached_direct;
    // (round SQUARES) the cache read at a point jittered within one cell (cache_jittered - Binder et al.): a mirror's hit
    // shows its cell as the picture's, a flat square at the point itself
    vec3 read_at = cache_jittered(h.position, ng, rng);
    if (list_footprint > 0.0 && list_footprint >= cache_cell_side(h.position) &&
        cache_may_end(brdf_specular_albedo(h.material.f0, max(dot(n, v), 1.0e-4), h.material.roughness)) &&
        cache_lookup_whole(read_at, ng, cached, cached_direct)) {
        lit = (max(h.emitted, vec3(0.0)) + reflectance * (cached_direct + cached)) * list.eye.w;
        lit = any(isnan(lit)) || any(isinf(lit)) ? vec3(0.0) : lit;
        return true;
    }
    vec3 p = h.position + ng * local_light_offset(h.position);
    vec3 toward;
    // (round FA) the hit's local lights from candidates of its own, not a light grid cell's picks: the pass keeps no
    // history, so a cell's shared error each frame (the same over 128 units) reached the frame whole - the shine on BO's
    // kickers and planter brightening and darkening from frame to frame (vulkan_light_list.h ll_cell_candidates); more
    // of them than GI's 8 (LIST_HIT_CANDIDATES - RIS, Talbot et al. 2005): its one sample is the picture's, no reuse
    ll_cell_candidates = false;
    vec3 incident = light_sample(p, n, ng, h.lift, LIST_RAYS, rng, toward);
    vec3 direct = max(incident.r, max(incident.g, incident.b)) > 0.0 ? path_bsdf_cosine(h.material, n, v, toward) * incident
                                                                     : vec3(0.0);
    lit = (max(h.emitted, vec3(0.0)) + direct + reflectance * cache_bounce(read_at, ng)) * list.eye.w;
    if (any(isnan(lit)) || any(isinf(lit))) {
        lit = vec3(0.0);
    }
    return true;
}
)";

// A compute pass's GLSL: the version, the defines, the ray-query extension, the material table and the geometry table
// where it shades hits, its body.
std::string compute_source(const char* body, bool multisampled, bool materials, bool sky = false, bool listed = false)
{
    std::string source = "#version 460\n";
    if (multisampled) {
        source += "#define MULTISAMPLED\n";
    }
    if (sky) {
        source += "#define SKY\n" + rt_sky_rays_glsl(kBindingSky);
    }
    source += "#extension GL_EXT_ray_query : require\n";
    if (materials) {
        source += "#define THUG2_MATERIAL_SET 1\n";
        source += material_glsl();
    }
    source += "#define THUG2_GEOMETRY_SET 0\n#define THUG2_GEOMETRY_BINDING 7\n";
    source += scene_geometry_glsl();
    source += rt::kDisplayTransferGlsl;
    source += "#define HIT_LAMPS " + std::to_string(kHitLamps) + "\n"; // (round O: the hits' lamps)
    // (round M) the hits' surface without a map: the material table's painted surface
    source += "#define HIT_F0 " + std::to_string(std::get<0>(rt::material_f0(rt::MaterialKind::kPainted))) +
              "\n#define HIT_ROUGHNESS " + std::to_string(rt::material_values(rt::MaterialKind::kPainted).roughness) + "\n";
    // the reflecting surfaces' materials without a surface map (the material table's): water, glass and lacquer (the
    // game's shine on anything else)
    const auto material_defines = [&source](const char* name, rt::MaterialKind kind) {
        source += std::string("#define ") + name + "_F0 " + std::to_string(std::get<0>(rt::material_f0(kind))) +
                  "\n#define " + name + "_ROUGHNESS " + std::to_string(rt::material_values(kind).roughness) + "\n";
    };
    material_defines("WATER", rt::MaterialKind::kWater);
    material_defines("GLASS", rt::MaterialKind::kGlass);
    material_defines("LACQUER", rt::MaterialKind::kLacquer);
    // (round U2) which classes reflect in place - GI's wherever it lit the view (rt_surface_class.h in_place_material)
    source += rt::in_place_materials_glsl("REFLECT_IN_PLACE", "reflect_in_place_material");
    source += rt_lamp_glsl();
    source += rt::brdf::brdf_glsl(); // (round M's light model)
    std::string text = body;
    if (listed && materials) {
        // (round WF) the hits of a view ReSTIR GI lit: the light list and the radiance cache (the scene declared first:
        // the light rays' library reads it)
        const std::string scene_line = "layout(set = 0, binding = 0) uniform accelerationStructureEXT u_scene;\n";
        const std::size_t at = text.find(scene_line);
        if (at != std::string::npos) {
            text.erase(at, scene_line.size());
        }
        source += scene_line;
        source += cutout_rays_glsl();
        source += hit_surface_glsl();
        source += rt::path::kPathGlsl;
        source += kListGlsl;
        source += "const uint SKY_WIDTH = " + std::to_string(rt::lights::kSkyGridWidth) + "u;\n";
        source += "const uint SKY_HEIGHT = " + std::to_string(rt::lights::kSkyGridHeight) + "u;\n";
        source += "const uint CACHE_CAPACITY = " + std::to_string(kRadianceCacheCapacity) + "u;\n";
        source += "const uint CACHE_PROBES = " + std::to_string(kRadianceCacheProbes) + "u;\n";
        source += "const float CACHE_CELL_LEAST = " + std::to_string(kRadianceCacheCellLeast) + ";\n";
        source += light_instances_glsl();
        source += "#define SHARED_ROWS " + std::to_string(kSharedSurfaceRows) + "u\n"; // (round RR4: the primary surfaces')
        source += rt::lights::kLightListGlsl;
        source += light_pool_reader_glsl("list.pool"); // (round SK: the local lights resampled as GI's)
        source += light_grid_reader_glsl("list.grid"); // (round DO: ... from the light grid's cells inside it)
        source += local_light_glsl();
        // (round FA) the hits' local lights' RIS candidates (light_sample_glsl's LL_LOCAL_CANDIDATES; GI's 8)
        source += "#define LL_LOCAL_CANDIDATES " + std::to_string(kListHitCandidates) + "u\n";
        source += light_sample_glsl();
        source += kListHitGlsl;
    }
    source += text;
    return source;
}

// (added by the decals - vulkan_scatter.h) The trace's body with the puddles: where the decals' wet mask (kBindingWet)
// has a puddle and the surface shown is the world's, it reflects as water does - its reflectivity the mask's (if more
// than its own), rt::kReflectWaterF0 face-on and Schlick's curve, the whole of it (no environment mask). (Round W2) A
// surface the light model shades through its map (CLASS_SURFACE) is the world shader's wet material instead - its F0
// and roughness taken toward water's by the mask's flat water share exactly as the world shader takes them (ff_shaders.cpp
// kTrailWet: rain.h wet_brdf_material's twin), the reflection added by the share its own shading left out; and the
// standing water's normal carries the rain's rings there (rain_ripple, the world shader's), so a puddle's reflection
// trembles as its own shading does. Made from kTraceBody by putting lines in, so the trace without it is the same text
// as ever. Empty if a line wasn't found.
std::string wet_trace_body()
{
    std::string body = kTraceBody;
    const auto put = [&body](const std::string& at_text, const std::string& added, bool replace) {
        const std::size_t at = body.find(at_text);
        if (at == std::string::npos) {
            return false;
        }
        body.replace(at, at_text.size(), replace ? added : at_text + added);
        return true;
    };
    const bool ok =
        put("layout(set = 0, binding = 8, rgba16f) uniform writeonly image2D o_base;\n",
            "layout(set = 0, binding = 13) uniform sampler2D u_wet;\n" + std::string(rain::glsl_constants()) +
                rain::ripple_glsl(),
            false) &&
        put("float reflectivity = material(id).reflectivity;\n",
            "            float wet = (geometry_record(shown_instance).instance_flags &\n"
            "                         INSTANCE_OBJECT) == 0u ? clamp(texelFetch(u_wet, p, 0).r, 0.0, 1.0) : 0.0;\n"
            "            bool puddle = wet > reflectivity;\n"
            "            reflectivity = max(reflectivity, wet);\n",
            false) &&
        put("                    // (puddles)\n",
            "                    float wet_surface = kind == CLASS_SURFACE ? wet : 0.0;\n"
            "                    if (puddle && kind != CLASS_SURFACE) {\n                        kind = CLASS_WATER;\n"
            "                        mask = wet;\n                        painted = false;\n                    }\n",
            true) &&
        put("                        f0 = surface.f0 >= HIT_METAL_F0 ? albedo : vec3(surface.f0);\n",
            "                        f0 = mix(f0, vec3(RAIN_WATER_F0), wet_surface);\n"
            "                        r = mix(r, RAIN_WATER_ROUGHNESS, wet_surface);\n",
            false) &&
        put("                    float cosine = clamp(-dot(view, sn), 0.0, 1.0);\n",
            "                    if (wet > 0.0 && sn.y > 0.0) {\n"
            "                        vec2 rings = rain_ripple(point.xz, vec4(pass.rays.yzw, pass.surface.x));\n"
            "                        sn = normalize(mix(sn, normalize(vec3(-rings.x, 1.0, -rings.y)), wet));\n"
            "                    }\n",
            false);
    return ok ? body : std::string();
}

VkPipeline make_compute(VkDevice device, VkPipelineLayout layout, const std::string& source, std::string* error)
{
    const VkShaderModule module = make_module(device, RtShaderStage::kCompute, source, error);
    if (module == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    const VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .pNext = nullptr,
                                           .flags = pipeline_statistics_flags(), // (round PERF3)
                                           .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                     .module = module,
                                                     .pName = "main",
                                                     .pSpecializationInfo = nullptr},
                                           .layout = layout,
                                           .basePipelineHandle = VK_NULL_HANDLE,
                                           .basePipelineIndex = -1};
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult made = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    log_pipeline_statistics(device, pipeline, source); // (round PERF3: with frame_profile)
    if (made != VK_SUCCESS) {
        *error = "vkCreateComputePipelines failed";
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

// Set 0's layout, the sampler and the check's pipeline layout (once).
bool ensure_layouts(Backend& state, std::string* error)
{
    ReflectionState& own = reflections();
    if (own.set_layout != VK_NULL_HANDLE) {
        return true;
    }
    const VkDevice device = state.context.device();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(state.context.physical_device(), &properties);
    own.standard_samples = properties.limits.standardSampleLocations == VK_TRUE;
    std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
    for (uint32_t binding = 0; binding < kBindingCount; ++binding) {
        VkDescriptorType type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (binding == kBindingScene) {
            type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        } else if (binding == kBindingDepth || binding == kBindingSky || binding == kBindingSky + 1 ||
                   binding == kBindingWet) {
            type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        } else if (binding == kBindingOut || binding == kBindingIn || binding == kBindingBase ||
                   binding == kBindingSkyCloudLight || binding == kBindingSkyCloudInfo) {
            type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        } else if (binding == kBindingBlock || binding == kBindingListBlock) {
            type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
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
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = VK_FILTER_NEAREST;
    sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.maxLod = 0.0F;
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.set_layout) != VK_SUCCESS) {
        own.set_layout = VK_NULL_HANDLE;
        *error = "the descriptor layout";
        return false;
    }
    if (vkCreateSampler(device, &sampler_info, nullptr, &own.sampler) != VK_SUCCESS) {
        own.sampler = VK_NULL_HANDLE;
        *error = "the sampler";
        return false;
    }
    const VkPushConstantRange constants{.stageFlags = kStages, .offset = 0, .size = kPushBytes};
    const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                 .pNext = nullptr,
                                                 .flags = 0,
                                                 .setLayoutCount = 1,
                                                 .pSetLayouts = &own.set_layout,
                                                 .pushConstantRangeCount = 1,
                                                 .pPushConstantRanges = &constants};
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.surface_layout) != VK_SUCCESS) {
        own.surface_layout = VK_NULL_HANDLE;
        *error = "the check's pipeline layout";
        return false;
    }
    return true;
}

// The pass's layouts, the vertex shader and the trace pipelines (once; the material table must be ready).
bool ensure_objects(Backend& state, std::string* error)
{
    ReflectionState& own = reflections();
    if (own.trace.back() != VK_NULL_HANDLE) {
        return true;
    }
    if (!ensure_layouts(state, error)) {
        return false;
    }
    const VkDevice device = state.context.device();
    if (own.layout == VK_NULL_HANDLE) {
        own.material_layout = state.materials.layout();
        const std::array<VkDescriptorSetLayout, 2> sets{own.set_layout, own.material_layout};
        const VkPushConstantRange constants{.stageFlags = kStages, .offset = 0, .size = kPushBytes};
        const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .setLayoutCount = static_cast<uint32_t>(sets.size()),
                                                     .pSetLayouts = sets.data(),
                                                     .pushConstantRangeCount = 1,
                                                     .pPushConstantRanges = &constants};
        if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.layout) != VK_SUCCESS) {
            own.layout = VK_NULL_HANDLE;
            *error = "the pipeline layout";
            return false;
        }
    }
    if (own.vertex == VK_NULL_HANDLE) {
        own.vertex = make_module(device, RtShaderStage::kVertex, kVertexSource, error);
        if (own.vertex == VK_NULL_HANDLE) {
            return false;
        }
    }
    for (std::size_t variant = 0; variant < own.trace.size(); ++variant) {
        if (core::at(own.trace, variant) == VK_NULL_HANDLE) {
            core::at(own.trace, variant) = make_compute(
                device, own.layout, compute_source(kTraceBody, (variant & 1U) != 0, true, variant >= 2), error);
            if (core::at(own.trace, variant) == VK_NULL_HANDLE) {
                return false;
            }
        }
    }
    return true;
}

// The apply pass's pipeline for a colour target (made on first use).
VkPipeline apply_pipeline(Backend& state, VkFormat format, VkSampleCountFlagBits samples, std::string* error)
{
    ReflectionState& own = reflections();
    for (const ApplyPipeline& made : own.applies) {
        if (made.format == format && made.samples == samples) {
            return made.pipeline;
        }
    }
    const VkDevice device = state.context.device();
    const VkShaderModule fragment =
        make_module(device, RtShaderStage::kFragment, std::string("#version 460\n") + kApplyBody, error);
    if (fragment == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .pNext = nullptr,
         .flags = 0,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = own.vertex,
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
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0F;
    const VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .rasterizationSamples = samples,
        .sampleShadingEnable = VK_FALSE,
        .minSampleShading = 0.0F,
        .pSampleMask = nullptr,
        .alphaToCoverageEnable = VK_FALSE,
        .alphaToOneEnable = VK_FALSE};
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    // colour toward the reflection by its weight: src (premultiplied) + (dst x (1 - a)); alpha kept
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE; // (premultiplied: the shader writes the reflection x its weight)
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo blending{};
    blending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blending.attachmentCount = 1;
    blending.pAttachments = &blend;
    const std::array<VkDynamicState, 2> dynamic_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<uint32_t>(dynamic_states.size());
    dynamic.pDynamicStates = dynamic_states.data();
    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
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
    const VkResult made = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, fragment, nullptr);
    if (made != VK_SUCCESS) {
        *error = "vkCreateGraphicsPipelines failed";
        return VK_NULL_HANDLE;
    }
    own.applies.push_back({.format = format, .samples = samples, .pipeline = pipeline});
    return pipeline;
}

// The image a surface draws into (a texture's level 0, a render target's, a depth surface's) - as R5's pass finds it.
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

// The inverse of a 4x4 matrix (Gauss-Jordan with partial pivoting); false when it is singular.
bool invert(Matrix matrix, Matrix* inverse)
{
    Matrix result{};
    for (std::size_t i = 0; i < kMatrixSide; ++i) {
        core::at(core::at(result, i), i) = 1.0;
    }
    for (std::size_t column = 0; column < kMatrixSide; ++column) {
        std::size_t pivot = column;
        for (std::size_t row = column + 1; row < kMatrixSide; ++row) {
            if (std::abs(core::at(core::at(matrix, row), column)) > std::abs(core::at(core::at(matrix, pivot), column))) {
                pivot = row;
            }
        }
        const double top = core::at(core::at(matrix, pivot), column);
        if (std::abs(top) < kSingular) {
            return false;
        }
        std::swap(core::at(matrix, pivot), core::at(matrix, column));
        std::swap(core::at(result, pivot), core::at(result, column));
        for (std::size_t k = 0; k < kMatrixSide; ++k) {
            core::at(core::at(matrix, column), k) /= top;
            core::at(core::at(result, column), k) /= top;
        }
        for (std::size_t row = 0; row < kMatrixSide; ++row) {
            if (row == column) {
                continue;
            }
            const double factor = core::at(core::at(matrix, row), column);
            for (std::size_t k = 0; k < kMatrixSide; ++k) {
                core::at(core::at(matrix, row), k) -= factor * core::at(core::at(matrix, column), k);
                core::at(core::at(result, row), k) -= factor * core::at(core::at(result, column), k);
            }
        }
    }
    *inverse = result;
    return true;
}

// The matrix (column vectors) that takes world space to (pixel x, pixel y, depth, 1) in the target's pixels: view x
// projection (their product transposed: Direct3D's row vectors), then clip space to Direct3D 9's pixels (centres at
// whole coordinates, y down) and the viewport's depth range.
Matrix world_to_pixel(const rt::ViewDrawn& view)
{
    Matrix view_projection{}; // row vectors: clip = world x view x projection
    for (std::size_t row = 0; row < kMatrixSide; ++row) {
        for (std::size_t column = 0; column < kMatrixSide; ++column) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kMatrixSide; ++k) {
                sum += static_cast<double>(core::at(core::at(view.camera.view, row), k)) *
                       static_cast<double>(core::at(core::at(view.camera.projection, k), column));
            }
            core::at(core::at(view_projection, row), column) = sum;
        }
    }
    const double x = core::at(view.rect, 0);
    const double y = core::at(view.rect, 1);
    const double width = std::max(1U, core::at(view.rect, 2));
    const double height = std::max(1U, core::at(view.rect, 3));
    const double near_z = core::at(view.depth_range, 0);
    const double depth_span = std::max(1e-6, static_cast<double>(core::at(view.depth_range, 1)) - near_z);
    const Matrix pixel_from_clip{{{width / 2.0, 0.0, 0.0, x + (width / 2.0)},
                                  {0.0, -height / 2.0, 0.0, y + (height / 2.0)},
                                  {0.0, 0.0, depth_span, near_z},
                                  {0.0, 0.0, 0.0, 1.0}}};
    Matrix out{};
    for (std::size_t row = 0; row < kMatrixSide; ++row) {
        for (std::size_t column = 0; column < kMatrixSide; ++column) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kMatrixSide; ++k) {
                // (clip_from_world is view_projection transposed)
                sum += core::at(core::at(pixel_from_clip, row), k) * core::at(core::at(view_projection, column), k);
            }
            core::at(core::at(out, row), column) = sum;
        }
    }
    return out;
}

std::array<double, 3> apply(const Matrix& matrix, const std::array<double, 4>& point)
{
    std::array<double, 4> out{};
    for (std::size_t row = 0; row < kMatrixSide; ++row) {
        double sum = 0.0;
        for (std::size_t k = 0; k < kMatrixSide; ++k) {
            sum += core::at(core::at(matrix, row), k) * core::at(point, k);
        }
        core::at(out, row) = sum;
    }
    const double w = std::abs(out.back()) > kSingular ? out.back() : 1.0;
    return {out.at(0) / w, out.at(1) / w, out.at(2) / w};
}

// The angle one pixel spans at the viewport's centre (radians): the footprint's growth along a ray.
float pixel_angle(const Matrix& to_world, const rt::ViewDrawn& view)
{
    const double x = core::at(view.rect, 0) + (core::at(view.rect, 2) / 2.0);
    const double y = core::at(view.rect, 1) + (core::at(view.rect, 3) / 2.0);
    constexpr double kDepth = 0.5;
    const std::array<double, 3> eye{core::at(view.camera.position, 0), core::at(view.camera.position, 1),
                                    core::at(view.camera.position, 2)};
    const std::array<double, 3> one = apply(to_world, {x, y, kDepth, 1.0});
    const std::array<double, 3> next = apply(to_world, {x + 1.0, y, kDepth, 1.0});
    double dot = 0.0;
    double length_one = 0.0;
    double length_next = 0.0;
    for (std::size_t k = 0; k < 3; ++k) {
        const double towards_one = core::at(one, k) - core::at(eye, k);
        const double towards_next = core::at(next, k) - core::at(eye, k);
        dot += towards_one * towards_next;
        length_one += towards_one * towards_one;
        length_next += towards_next * towards_next;
    }
    if (!(length_one > 0.0) || !(length_next > 0.0)) {
        return 0.0F;
    }
    const double cosine = dot / std::sqrt(length_one * length_next);
    return static_cast<float>(std::acos(std::clamp(cosine, -1.0, 1.0)));
}

std::array<float, kMatrixFloats> column_major(const Matrix& matrix)
{
    std::array<float, kMatrixFloats> out{};
    for (std::size_t column = 0; column < kMatrixSide; ++column) {
        for (std::size_t row = 0; row < kMatrixSide; ++row) {
            core::at(out, (column * kMatrixSide) + row) = static_cast<float>(core::at(core::at(matrix, row), column));
        }
    }
    return out;
}

// Where sample 0 of a multisampled target is, from the pixel's centre (Vulkan's standard sample locations; the centre
// when the device doesn't use them, or for one sample) - as R5's pass reads the depth.
std::array<float, 2> sample_zero_offset(VkSampleCountFlagBits samples, bool standard)
{
    if (!standard) {
        return {0.0F, 0.0F};
    }
    constexpr std::array<float, 2> kTwo{0.75F, 0.75F};
    constexpr std::array<float, 2> kFour{0.375F, 0.125F};
    constexpr std::array<float, 2> kEight{0.5625F, 0.3125F};
    constexpr std::array<float, 2> kSixteen{0.5625F, 0.5625F};
    constexpr float kCentre = 0.5F;
    const auto from_centre = [](const std::array<float, 2>& at) {
        return std::array<float, 2>{at.front() - kCentre, at.back() - kCentre};
    };
    switch (samples) {
    case VK_SAMPLE_COUNT_2_BIT:
        return from_centre(kTwo);
    case VK_SAMPLE_COUNT_4_BIT:
        return from_centre(kFour);
    case VK_SAMPLE_COUNT_8_BIT:
        return from_centre(kEight);
    case VK_SAMPLE_COUNT_16_BIT:
        return from_centre(kSixteen);
    default:
        return {0.0F, 0.0F};
    }
}

// IEEE half to float (the read-back of the 16-bit image).
float from_half(uint16_t half)
{
    constexpr uint32_t kExponentShift = 10;
    constexpr uint32_t kExponentMask = 0x1F;
    constexpr uint32_t kMantissaMask = 0x3FF;
    constexpr int kBias = 15;
    const uint32_t sign = (static_cast<uint32_t>(half) >> 15U) & 1U;
    const uint32_t exponent = (static_cast<uint32_t>(half) >> kExponentShift) & kExponentMask;
    const uint32_t mantissa = static_cast<uint32_t>(half) & kMantissaMask;
    float value = 0.0F;
    if (exponent == 0) {
        value = std::ldexp(static_cast<float>(mantissa), 1 - kBias - static_cast<int>(kExponentShift));
    } else if (exponent == kExponentMask) {
        value = mantissa == 0 ? std::numeric_limits<float>::infinity() : std::numeric_limits<float>::quiet_NaN();
    } else {
        value = std::ldexp(static_cast<float>(mantissa | (1U << kExponentShift)),
                           static_cast<int>(exponent) - kBias - static_cast<int>(kExponentShift));
    }
    return sign != 0 ? -value : value;
}

// --- the viewports' images ---------------------------------------------------------------------------------------

// The slot for a viewport (made, or made again when the size changed; the least recently used one dropped when all are
// taken); null when its image can't be made.
ViewSlot* slot_for(Backend& state, const std::array<uint32_t, 4>& rect, const Extent& target)
{
    ReflectionState& own = reflections();
    ++own.uses;
    for (const std::unique_ptr<ViewSlot>& slot : own.slots) {
        if (slot->rect == rect && slot->target.width == target.width && slot->target.height == target.height) {
            slot->last_use = own.uses;
            return slot.get();
        }
    }
    if (own.slots.size() >= kViewSlots) {
        const auto oldest = std::ranges::min_element(
            own.slots, {}, [](const std::unique_ptr<ViewSlot>& slot) { return slot->last_use; });
        retire_image(state, &(*oldest)->reflection);
        retire_image(state, &(*oldest)->base);
        own.slots.erase(oldest);
    }
    auto made_slot = std::make_unique<ViewSlot>();
    made_slot->rect = rect;
    made_slot->target = target;
    made_slot->last_use = own.uses;
    const ImageRequest request{.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = {.width = core::at(rect, 2), .height = core::at(rect, 3)},
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               // (sampled too: the memory's images get their view for it)
                               .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                               .alpha_one = false};
    if (!state.memory.create_image(request, &made_slot->reflection) ||
        !state.memory.create_image(request, &made_slot->base)) {
        state.memory.destroy_image(&made_slot->reflection);
        state.memory.destroy_image(&made_slot->base);
        if (first_report(state, kReportImages)) {
            get_log("vulkan: rt_reflections: the viewport's image (%ux%u) couldn't be made - the pass skipped there",
                    core::at(rect, 2), core::at(rect, 3));
        }
        return nullptr;
    }
    made_slot->reflection.resting = VK_IMAGE_LAYOUT_GENERAL; // (storage images: written and read in place)
    made_slot->base.resting = VK_IMAGE_LAYOUT_GENERAL;
    own.slots.push_back(std::move(made_slot));
    return own.slots.back().get();
}

// A new image moved to GENERAL (every texel is written by the trace before anything reads it).
void prepare_slot(VkCommandBuffer commands, ViewSlot* slot)
{
    VkImageMemoryBarrier barrier{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                       .pNext = nullptr,
                                       .srcAccessMask = 0,
                                       .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                       .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                       .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                       .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                       .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                       .image = slot->reflection.image,
                                       .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                            .baseMipLevel = 0,
                                                            .levelCount = 1,
                                                            .baseArrayLayer = 0,
                                                            .layerCount = 1}};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &barrier);
    barrier.image = slot->base.image;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &barrier);
    slot->reflection.layout = VK_IMAGE_LAYOUT_GENERAL;
    slot->base.layout = VK_IMAGE_LAYOUT_GENERAL;
    slot->fresh = false;
}

// The depth moved to be sampled by the compute pass (from whatever wrote it) and back to its resting layout after.
void depth_barrier(VkCommandBuffer commands, Image* depth, VkImageLayout layout, bool to_compute)
{
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkImageMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = to_compute ? VkAccessFlags{VK_ACCESS_MEMORY_WRITE_BIT} : VkAccessFlags{0},
        .dstAccessMask = to_compute ? VkAccessFlags{VK_ACCESS_SHADER_READ_BIT}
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
    vkCmdPipelineBarrier(commands, to_compute ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         to_compute ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : tests, 0, 0, nullptr, 0, nullptr, 1,
                         &barrier);
    depth->layout = layout;
}

// (round WF) A trace lit by the light list (on first use; null - logged once - when it can't be made): `wet` the puddles'
// (single-sampled), else by the depth's samples, with or without the sky.
VkPipeline listed_pipeline(Backend& state, bool wet, bool multisampled, bool sky)
{
    ReflectionState& own = reflections();
    const std::size_t index = wet ? 4U + (sky ? 1U : 0U) : (multisampled ? 1U : 0U) + (sky ? 2U : 0U);
    VkPipeline& made = core::at(own.trace_listed, index);
    if (made != VK_NULL_HANDLE || own.listed_failed) {
        return made;
    }
    std::string error = "the trace's text: a line the puddles are put in by isn't in it";
    const std::string body = wet ? wet_trace_body() : std::string(kTraceBody);
    if (!body.empty()) {
        made = make_compute(state.context.device(), own.layout,
                            compute_source(body.c_str(), !wet && multisampled, true, sky, true), &error);
    }
    if (made == VK_NULL_HANDLE) {
        own.listed_failed = true;
        own.listed_error = error;
        get_log("vulkan: rt_reflections: the trace lit by the light list couldn't be made (%s) - the hits keep the light "
                "store's light",
                error.c_str());
    }
    return made;
}

ListBlock list_block_of(const FrameLightList& frame_list, const SceneView& scene, uint64_t frame, uint64_t primary = 0)
{
    ListBlock block;
    block.primary = {static_cast<uint32_t>(primary & 0xFFFFFFFFULL), static_cast<uint32_t>(primary >> 32U), 0U, 0U};
    block.counts = {frame_list.entries, 0U, static_cast<uint32_t>(frame & 0xFFFFFFFFULL), frame_list.cache_on ? 1U : 0U};
    block.instances = {static_cast<uint32_t>(scene.instances_address & 0xFFFFFFFFULL),
                       static_cast<uint32_t>(scene.instances_address >> 32U), scene.instances, 0U};
    block.sun = frame_list.sun;
    block.sun_radiance = frame_list.sun_radiance;
    block.sky = {frame_list.sky_dist, 0.0F, 0.0F, 0.0F};
    block.eye = {core::at(frame_list.eye, 0), core::at(frame_list.eye, 1), core::at(frame_list.eye, 2),
                 rt::frame_pre_exposure()};
    block.cache_cells = {frame_list.cache_cells, 0.0F, 0.0F, 0.0F};
    block.pool = frame_list.pool;
    block.grid = frame_list.grid;
    return block;
}

void push_list_descriptors(VkCommandBuffer commands, const FrameLightList& frame_list, const RingSpan& block)
{
    const ReflectionState& own = reflections();
    const auto whole = [](VkBuffer buffer) { return VkDescriptorBufferInfo{.buffer = buffer, .offset = 0, .range = VK_WHOLE_SIZE}; };
    const std::array<VkDescriptorBufferInfo, kListBuffers> buffers{
        whole(frame_list.table),      whole(frame_list.emitters),  whole(frame_list.lamps),
        whole(frame_list.membership), whole(frame_list.slots),     whole(frame_list.sky_cells),
        whole(frame_list.sky_alias),  whole(frame_list.cache)};
    const VkDescriptorBufferInfo block_info{.buffer = block.buffer, .offset = block.offset, .range = sizeof(ListBlock)};
    std::array<VkWriteDescriptorSet, kListBuffers + 1> writes{};
    for (uint32_t i = 0; i < writes.size(); ++i) {
        VkWriteDescriptorSet& one = core::at(writes, i);
        one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        one.dstBinding = kBindingList + i;
        one.descriptorCount = 1;
        one.descriptorType = i < kListBuffers ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        one.pBufferInfo = i < kListBuffers ? &core::at(buffers, i) : &block_info;
    }
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                              static_cast<uint32_t>(writes.size()), writes.data());
}

// The trace's descriptors: the scene, the depth, the image written, the block and the geometry table.
void push_trace_descriptors(VkCommandBuffer commands, VkAccelerationStructureKHR tlas, const Image* depth,
                            const Image* out, const Image* base, const RingSpan& block, const SceneView& scene,
                            const RtSkyForRays* sky)
{
    const ReflectionState& own = reflections();
    const VkWriteDescriptorSetAccelerationStructureKHR structure{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &tlas};
    const VkDescriptorImageInfo depth_info{.sampler = own.sampler,
                                           .imageView = depth->view,
                                           .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo out_info{
        .sampler = VK_NULL_HANDLE, .imageView = out->view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo base_info{
        .sampler = VK_NULL_HANDLE, .imageView = base->view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorBufferInfo block_info{.buffer = block.buffer, .offset = block.offset, .range = sizeof(TraceBlock)};
    const VkDescriptorBufferInfo geometry_info{.buffer = scene.geometry, .offset = 0, .range = scene.geometry_bytes};
    const auto write = [](uint32_t binding, VkDescriptorType type) {
        VkWriteDescriptorSet one{};
        one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        one.dstBinding = binding;
        one.descriptorCount = 1;
        one.descriptorType = type;
        return one;
    };
    std::array writes{
        write(kBindingScene, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
        write(kBindingDepth, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        write(kBindingOut, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        write(kBindingBlock, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
        write(kBindingGeometry, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        write(kBindingBase, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
    };
    writes.at(0).pNext = &structure;
    writes.at(1).pImageInfo = &depth_info;
    writes.at(2).pImageInfo = &out_info;
    writes.at(3).pBufferInfo = &block_info;
    writes.at(4).pBufferInfo = &geometry_info;
    writes.back().pImageInfo = &base_info;
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                              static_cast<uint32_t>(writes.size()), writes.data());
    if (sky != nullptr) {
        // (added by the sky) the misses' sky
        std::array sky_writes{
            write(kBindingSky, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
            write(kBindingSky + 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
            write(kBindingSkyCloudLight, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
            write(kBindingSkyCloudInfo, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        };
        sky_writes.at(0).pImageInfo = &sky->sky_view;
        sky_writes.at(1).pImageInfo = &sky->transmittance;
        sky_writes.at(2).pImageInfo = &sky->cloud_light;
        sky_writes.at(3).pImageInfo = &sky->cloud_info;
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                                  static_cast<uint32_t>(sky_writes.size()), sky_writes.data());
    }
}

// The colour mixed toward the reflection over the viewport.
void record_apply(Backend& state, VkCommandBuffer commands, VkPipeline pipeline, Image* colour, const Image* reflection,
                  const Image* base, const std::array<int32_t, 4>& rect)
{
    (void)state;
    const ReflectionState& own = reflections();
    Memory::transition(commands, colour, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true);
    VkRenderingAttachmentInfo colour_info{};
    colour_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour_info.imageView = colour->attachment_view;
    colour_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_info.resolveMode = VK_RESOLVE_MODE_NONE;
    colour_info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    colour_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkRect2D area{.offset = {.x = core::at(rect, 0), .y = core::at(rect, 1)},
                        .extent = {.width = static_cast<uint32_t>(core::at(rect, 2)),
                                   .height = static_cast<uint32_t>(core::at(rect, 3))}};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = area;
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &colour_info;
    vkCmdBeginRendering(commands, &info);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkViewport viewport{.x = static_cast<float>(area.offset.x),
                              .y = static_cast<float>(area.offset.y),
                              .width = static_cast<float>(area.extent.width),
                              .height = static_cast<float>(area.extent.height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &area);
    const VkDescriptorImageInfo in_info{
        .sampler = VK_NULL_HANDLE, .imageView = reflection->view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo base_info{
        .sampler = VK_NULL_HANDLE, .imageView = base->view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (VkWriteDescriptorSet& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    writes.front().dstBinding = kBindingIn;
    writes.front().pImageInfo = &in_info;
    writes.back().dstBinding = kBindingBase;
    writes.back().pImageInfo = &base_info;
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, own.layout, 0,
                              static_cast<uint32_t>(writes.size()), writes.data());
    // (round FA - vulkan_debug_view.h) the reflections' light kept, or none in a debug view without them
    struct ApplyConstants {
        std::array<int32_t, 4> rect;
        std::array<float, 4> keep;
    };
    const ApplyConstants constants{.rect = rect,
                                   .keep = {(debug_terms() & debug_term::kReflections) != 0U ? 1.0F : 0.0F, 0.0F, 0.0F, 0.0F}};
    static_assert(sizeof(ApplyConstants) == kPushBytes, "the apply's push constants");
    vkCmdPushConstants(commands, own.layout, kStages, 0, kPushBytes, &constants);
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRendering(commands);
}

// The pass's block: the matrices, the settings and the frame record's lights.
TraceBlock trace_block(const Matrix& to_world, const rt::ViewDrawn& view, const std::array<int32_t, 4>& rect,
                       const std::array<float, 2>& sample, float angle)
{
    const ReflectionState& own = reflections();
    TraceBlock block;
    block.to_world = column_major(to_world);
    block.camera = {core::at(view.camera.position, 0), core::at(view.camera.position, 1),
                    core::at(view.camera.position, 2), sample.back()};
    block.params = {0.0F, kReflectionDistance, kOffsetScale, sample.front()};
    block.rect = rect;
    std::size_t lights = 0;
    for (const rt::Light& light : rt::frame_record().lights) {
        if (light.kind == rt::Light::Kind::kAmbient) {
            block.ambient = {core::at(light.colour, 0), core::at(light.colour, 1), core::at(light.colour, 2), 0.0F};
        } else if (light.kind == rt::Light::Kind::kDirectional && lights < kMaxLights) {
            core::at(block.light_direction, lights) = {core::at(light.direction, 0), core::at(light.direction, 1),
                                                       core::at(light.direction, 2), 0.0F};
            core::at(block.light_colour, lights) = {core::at(light.colour, 0), core::at(light.colour, 1),
                                                    core::at(light.colour, 2), 0.0F};
            ++lights;
        }
    }
    block.ambient.back() = angle;
    // (round BUDGET2: w the frame's number - a rough pixel's ray each frame)
    block.extra = {static_cast<int32_t>(kReflectionMask), static_cast<int32_t>(lights),
                   static_cast<int32_t>(kReflectedRayMask), static_cast<int32_t>(backend().frame & 0x7FFFFFFFU)};
    // (round W2: yzw and surface.x the rain's rings on standing water - vulkan_rain.h rain_ripples_now, the wet trace's)
    const std::array<float, 4> rings = rain_ripples_now();
    block.rays = {static_cast<float>(kRoughRays), core::at(rings, 0), core::at(rings, 1), core::at(rings, 2)};
    // (path tracing, stage 5: w 1 - ReSTIR GI traced this view's environment specular for the light model's surfaces -
    // vulkan_restir_gi.h; the surfaces shaded through their maps then take theirs from it, one owner)
    block.surface = {core::at(rings, 3), kSurfaceRoughest, kSurfaceConePerAlpha, restir_gi_lit_view(backend()) ? 1.0F : 0.0F};
    // (round O) the sun every effect lights by (rt_scene.h scene_sun): the hits' direct light is traced toward it
    const rt::SceneSun sun = rt::scene_sun();
    if (sun.found()) {
        block.sun = {core::at(sun.toward, 0), core::at(sun.toward, 1), core::at(sun.toward, 2), kSunReach};
        const rt::CelWorld world = rt::cel_world();
        const float exposure = rt::frame_pre_exposure();
        block.sun_light = {core::at(world.sun, 0) * exposure, core::at(world.sun, 1) * exposure,
                           core::at(world.sun, 2) * exposure, 0.0F};
    }
    // (round O) the lamps the lamps pass lit this frame (its order is before this pass's): the hits take their light as
    // the surfaces' own pixels do - the view's most important first, at most kHitLamps
    const Backend& state = backend();
    const RtLitLamps lit = rt_lights_lit_locked(state);
    if (lit.frame == state.frame && lit.scale > 0.0F) {
        const std::size_t count = std::min<std::size_t>(lit.lights.size(), kHitLamps);
        block.lamp_count = {static_cast<uint32_t>(count), 0U, 0U, 0U};
        block.lamp_scale = {lit.scale, 0.0F, 0.0F, 0.0F};
        for (std::size_t i = 0; i < count; ++i) {
            const rt::Emitter& light = core::at(lit.lights, i);
            HitLamp& record = core::at(block.lamps, i);
            record.at = {core::at(light.position, 0), core::at(light.position, 1), core::at(light.position, 2), light.size};
            record.colour = {core::at(light.colour, 0) * light.intensity, core::at(light.colour, 1) * light.intensity,
                             core::at(light.colour, 2) * light.intensity, light.reach};
            record.more = {std::bit_cast<float>(static_cast<uint32_t>(light.material)), light.core,
                           static_cast<float>(light.shape), 0.0F};
            record.shape = {core::at(light.axis, 0), core::at(light.axis, 1), core::at(light.axis, 2), light.half_length};
        }
    }
    return block;
}

} // namespace

void set_rt_reflection_settings(const RtReflectionSettings& settings)
{
    const RtReflectionSettings kept = settings;
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        reflections().settings = kept;
    }
    if (kept.on) {
        rt::add_view_listener(&listener());
    } else {
        rt::remove_view_listener(&listener());
    }
}

RtReflectionSettings rt_reflection_settings()
{
    const std::scoped_lock lock(backend().mutex);
    return reflections().settings;
}

bool rt_reflections_active(const Backend& state)
{
    return reflections().settings.on && ray_tracing_running(state);
}

VkImageUsageFlags rt_reflections_depth_usage(const Backend& state, VkFormat format)
{
    if (!reflections().settings.on || !state.context.ray_tracing_enabled()) {
        return 0;
    }
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(state.context.physical_device(), format, &properties);
    return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0 ? VK_IMAGE_USAGE_SAMPLED_BIT
                                                                                         : 0;
}

namespace {

// (added by the decals) The trace with the puddles (vulkan_scatter.h), single-sampled, with or without the sky - made on
// first use; null (logged once, the reason in `why` when given) when it can't be.
VkPipeline wet_pipeline(Backend& state, bool sky, std::string* why = nullptr)
{
    ReflectionState& own = reflections();
    VkPipeline& made = core::at(own.trace_wet, sky ? 1U : 0U);
    if (made == VK_NULL_HANDLE && !own.wet_failed) {
        std::string error = "the trace's text: a line the puddles are put in by (wet_trace_body) isn't in it";
        const std::string body = wet_trace_body();
        if (!body.empty()) {
            made = make_compute(state.context.device(), own.layout, compute_source(body.c_str(), false, true, sky), &error);
        }
        if (made == VK_NULL_HANDLE) {
            own.wet_failed = true;
            own.wet_error = error;
            get_log("vulkan: rt_reflections: the puddles' trace couldn't be made (%s) - puddles don't reflect",
                    error.c_str());
        }
    }
    if (made == VK_NULL_HANDLE && why != nullptr) {
        *why = own.wet_error;
    }
    return made;
}

// (round PERF5) Every trace a view with these samples can switch to while it plays - with or without the sky, the
// puddles' (single-sampled), lit by the light list when `listed` - made together at the view's first frame, behind the
// level's appearance. Made one by one on first use, a variant first needed in play (the first puddle seen with the sky)
// held the main loop for a driver compile of 1 - 2 s.
void make_view_traces(Backend& state, bool multisampled, bool listed)
{
    for (const bool sky : {false, true}) {
        if (!multisampled) {
            (void)wet_pipeline(state, sky);
        }
        if (listed) {
            (void)listed_pipeline(state, false, multisampled, sky);
            if (!multisampled) {
                (void)listed_pipeline(state, true, false, sky);
            }
        }
    }
}

} // namespace

bool make_rt_reflection_wet_trace(Backend& state, std::string* error)
{
    std::string why;
    const bool made = state.context.ray_tracing_enabled() && ensure_objects(state, &why) &&
                      wet_pipeline(state, false, &why) != VK_NULL_HANDLE && wet_pipeline(state, true, &why) != VK_NULL_HANDLE;
    if (!made && error != nullptr) {
        *error = why.empty() ? std::string("ray tracing isn't enabled") : why;
    }
    return made;
}

bool make_rt_reflection_listed_traces(Backend& state, std::string* error)
{
    std::string why;
    bool made = state.context.ray_tracing_enabled() && ensure_objects(state, &why);
    for (int k = 0; made && k < 6; ++k) {
        made = listed_pipeline(state, k >= 4, k < 4 && (k & 1) != 0, k < 4 ? (k & 2) != 0 : (k & 1) != 0) != VK_NULL_HANDLE;
    }
    if (!made && error != nullptr) {
        *error = !reflections().listed_error.empty() ? reflections().listed_error
                 : why.empty()                       ? std::string("ray tracing isn't enabled")
                                                     : why;
    }
    return made;
}

std::array<uint32_t, 4> rt_reflection_list_pool(const FrameLightList& list) { return list_block_of(list, SceneView{}, 0).pool; }

std::array<uint32_t, 4> rt_reflection_list_grid(const FrameLightList& list) { return list_block_of(list, SceneView{}, 0).grid; }

bool rt_reflection_listed_traces_resample_pool()
{
    const std::string source = compute_source(kTraceBody, false, true, false, true);
    return source.find(light_pool_reader_glsl("list.pool")) != std::string::npos &&
           source.find("uvec4 pool;") != std::string::npos &&
           source.find(light_grid_reader_glsl("list.grid")) != std::string::npos && // (round DO)
           source.find("uvec4 grid;") != std::string::npos &&
           // (round FA) ... but its hits' candidates their own, not a cell's shared picks, and kListHitCandidates of them
           source.find("ll_cell_candidates = false;") != std::string::npos &&
           source.find("#define LL_LOCAL_CANDIDATES " + std::to_string(kListHitCandidates) + "u") != std::string::npos;
}

bool record_rt_reflection_pass(Backend& state, const rt::ViewDrawn& view)
{
    ReflectionState& own = reflections();
    if (!own.settings.on || own.failed) {
        return false;
    }
    if (!ray_tracing_running(state)) {
        if (first_report(state, kReportNoRayTracing)) {
            get_log("vulkan: rt_reflections=1 but ray tracing isn't enabled ([Graphics] ray_tracing=1, and a device "
                    "with VK_KHR_ray_query) - no ray-traced reflections");
        }
        return false;
    }
    const SceneView scene = current_scene(state);
    if (scene.tlas == VK_NULL_HANDLE || scene.geometry == VK_NULL_HANDLE) {
        if (first_report(state, kReportNoScene)) {
            get_log("vulkan: rt_reflections: no acceleration structure for the scene yet - the reflection pass skipped");
        }
        return false;
    }
    // (added by the decals) the puddles' wet mask the decals drew for this viewport (single-sampled targets); (added by the
    // rain - vulkan_rain.h) the rain's when it drew one: its films and puddles over the decals' puddles
    const Image* const rain_wet = rain_wet_mask(state, view.rect);
    const Image* const wet = rain_wet != nullptr ? rain_wet : scatter_wet_mask(state, view.rect);
    if (scene.reflective_instances == 0 && wet == nullptr) {
        ++own.without_mirrors;
        if (first_report(state, kReportNoMirrors)) {
            get_log("vulkan: rt_reflections: nothing reflective in the scene (no environment-mapped material, none glossy by its surface map) - the "
                    "reflection pass skipped while that lasts");
        }
        return false;
    }
    if (!state.materials.ready() || state.materials.descriptor_set() == VK_NULL_HANDLE) {
        if (first_report(state, kReportNoMaterials)) {
            get_log("vulkan: rt_reflections: no material table - the reflection pass skipped");
        }
        return false;
    }
    Image* const colour = image_of_surface(core::at(state.targets, 0));
    Image* const depth = image_of_surface(state.depth);
    if (colour == nullptr || depth == nullptr || colour->attachment_view == VK_NULL_HANDLE ||
        (colour->aspect & VK_IMAGE_ASPECT_COLOR_BIT) == 0 || (depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) == 0 ||
        (depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0 || depth->view == VK_NULL_HANDLE ||
        depth->samples != colour->samples || depth->extent.width < colour->extent.width ||
        depth->extent.height < colour->extent.height) {
        if (first_report(state, kReportTargets)) {
            get_log("vulkan: rt_reflections: the bound targets can't be read (no samplable depth of the colour's size "
                    "and samples) - the reflection pass skipped there");
        }
        return false;
    }
    std::string error;
    const VkPipeline apply =
        ensure_objects(state, &error) ? apply_pipeline(state, colour->format, colour->samples, &error) : VK_NULL_HANDLE;
    if (apply == VK_NULL_HANDLE) {
        own.failed = true;
        if (first_report(state, kReportPipeline)) {
            get_log("vulkan: rt_reflections: the passes couldn't be made (%s) - no ray-traced reflections",
                    error.c_str());
        }
        return false;
    }
    if (own.material_layout != state.materials.layout()) {
        return false; // (the table was made again with another layout: not while the device lives)
    }
    // the viewport, inside the target
    const uint32_t left = std::min(core::at(view.rect, 0), colour->extent.width);
    const uint32_t top = std::min(core::at(view.rect, 1), colour->extent.height);
    const uint32_t width = std::min(core::at(view.rect, 2), colour->extent.width - left);
    const uint32_t height = std::min(core::at(view.rect, 3), colour->extent.height - top);
    if (width == 0 || height == 0) {
        return false;
    }
    rt::ViewDrawn clipped = view;
    clipped.rect = {left, top, width, height};
    Matrix to_world{};
    if (!invert(world_to_pixel(clipped), &to_world)) {
        return false;
    }
    ViewSlot* const slot = slot_for(state, clipped.rect, colour->extent);
    if (slot == nullptr) {
        return false;
    }
    const std::array<int32_t, 4> rect{static_cast<int32_t>(left), static_cast<int32_t>(top),
                                      static_cast<int32_t>(width), static_cast<int32_t>(height)};
    TraceBlock block = trace_block(to_world, view, rect, sample_zero_offset(colour->samples, own.standard_samples),
                                   pixel_angle(to_world, clipped));
    // (added by the sky) rt_sky: the misses see the sky drawn, not the game's environment map
    RtSkyForRays sky;
    const bool sky_seen = rt_sky_for_rays(state, clipped.rect, &sky);
    if (sky_seen) {
        block.sky_to_pixel = sky.to_pixel;
        block.sky_sun = sky.sun;
        block.sky_low = sky.low;
        block.sky_rect = sky.rect;
    }
    std::array<uint8_t, sizeof(TraceBlock)> block_bytes{};
    std::memcpy(block_bytes.data(), &block, sizeof(block));
    const std::optional<RingSpan> block_span = state.ring.copy(block_bytes, kUniformAlignment);
    if (!block_span) {
        return false;
    }

    // (round RR4) a view ReSTIR GI lit: each pixel's surface is the view's primary surface (found already there)
    const SharedPrimary primary = restir_gi_lit_view(state) ? view_primary_surfaces(state, view) : SharedPrimary{};
    VkCommandBuffer commands = outside_pass(state);
    if (slot->fresh) {
        prepare_slot(commands, slot);
    }
    // the scene's build (recorded earlier on this queue), the block's write and the last frame's reads of the image
    const VkMemoryBarrier ready{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                .pNext = nullptr,
                                .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                                                 VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT |
                                                 VK_ACCESS_SHADER_READ_BIT,
                                .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                                 VK_ACCESS_UNIFORM_READ_BIT};
    vkCmdPipelineBarrier(commands,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &ready, 0, nullptr, 0, nullptr);
    depth_barrier(commands, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true);

    // 1. the rays
    FrameLightList frame_list;
    const bool lit_by_list = restir_gi_frame_lights(state, &frame_list) && primary.address != 0 && primary.rect == rect;
    make_view_traces(state, colour->samples != VK_SAMPLE_COUNT_1_BIT, lit_by_list);
    const VkPipeline wet_trace =
        wet != nullptr && colour->samples == VK_SAMPLE_COUNT_1_BIT ? wet_pipeline(state, sky_seen) : VK_NULL_HANDLE;
    // (round WF) a view ReSTIR GI lit: its hits lit by the same light list and cache
    std::optional<RingSpan> list_span;
    VkPipeline listed = VK_NULL_HANDLE;
    if (lit_by_list) {
        listed = listed_pipeline(state, wet_trace != VK_NULL_HANDLE, colour->samples != VK_SAMPLE_COUNT_1_BIT, sky_seen);
        if (listed != VK_NULL_HANDLE) {
            const ListBlock list_block = list_block_of(frame_list, scene, state.frame, primary.address);
            std::array<uint8_t, sizeof(ListBlock)> list_bytes{};
            std::memcpy(list_bytes.data(), &list_block, sizeof(list_block));
            list_span = state.ring.copy(list_bytes, kUniformAlignment);
            listed = list_span ? listed : VK_NULL_HANDLE;
        }
    }
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                      listed != VK_NULL_HANDLE ? listed
                      : wet_trace != VK_NULL_HANDLE
                          ? wet_trace
                          : core::at(own.trace, (colour->samples != VK_SAMPLE_COUNT_1_BIT ? 1U : 0U) + (sky_seen ? 2U : 0U)));
    push_trace_descriptors(commands, scene.tlas, depth, &slot->reflection, &slot->base, *block_span, scene,
                           sky_seen ? &sky : nullptr);
    if (listed != VK_NULL_HANDLE) {
        push_list_descriptors(commands, frame_list, *list_span);
    }
    if (wet_trace != VK_NULL_HANDLE) {
        const VkDescriptorImageInfo wet_info{
            .sampler = own.sampler, .imageView = wet->view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet wet_write{};
        wet_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wet_write.dstBinding = kBindingWet;
        wet_write.descriptorCount = 1;
        wet_write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wet_write.pImageInfo = &wet_info;
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0, 1, &wet_write);
    }
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0,
                            nullptr);
    vkCmdDispatch(commands, (width + kGroupSide - 1) / kGroupSide, (height + kGroupSide - 1) / kGroupSide, 1);
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_SHADER_READ_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1,
                         &written, 0, nullptr, 0, nullptr);
    depth_barrier(commands, depth, depth->resting, false);

    // 2. the colour mixed
    record_apply(state, commands, apply, colour, &slot->reflection, &slot->base, rect);
    if (colour->layout != colour->resting) {
        Memory::transition(commands, colour, colour->resting);
    }
    state.bound = BoundState{};
    const uint64_t serial = state.frames.serial();
    colour->used = serial;
    depth->used = serial;
    slot->reflection.used = serial;
    slot->base.used = serial;
    ++own.passes;
    if (first_report(state, kReportFirstPass)) {
        get_log("vulkan: rt_reflections: the first reflection pass (%ux%u, %u reflective instances of %u)", width,
                height, scene.reflective_instances, scene.instances);
    }
    return true;
}

uint64_t rt_reflection_passes() { return reflections().passes; }

uint64_t rt_reflection_views_without_mirrors() { return reflections().without_mirrors; }

bool read_rt_reflection_image(Backend& state, const std::array<uint32_t, 4>& rect, RtReflectionTexels* out)
{
    *out = RtReflectionTexels{};
    for (const std::unique_ptr<ViewSlot>& slot : reflections().slots) {
        if (slot->rect != rect || slot->fresh) {
            continue;
        }
        if (!finish_work(state)) {
            return false;
        }
        Image* const image = &slot->reflection;
        constexpr std::size_t kChannels = 4;
        const std::size_t texels = static_cast<std::size_t>(image->extent.width) * image->extent.height;
        std::vector<uint8_t> bytes(texels * kChannels * sizeof(uint16_t));
        if (!state.memory.read_image_level(image, 0, &bytes)) {
            return false;
        }
        out->width = image->extent.width;
        out->height = image->extent.height;
        out->texels.resize(texels);
        for (std::size_t i = 0; i < texels; ++i) {
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                uint16_t half = 0;
                std::memcpy(&half, &core::at(bytes, ((i * kChannels) + channel) * sizeof(uint16_t)), sizeof(half));
                core::at(core::at(out->texels, i), channel) = from_half(half);
            }
        }
        return true;
    }
    return false;
}

TraceResult trace_surfaces_now(std::span<const SurfaceRay> rays, std::vector<SurfaceHit>* hits)
{
    hits->clear();
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    if (!ray_tracing_running(state) || rt::ray_tracing() == nullptr) {
        return TraceResult::kNoRayTracing;
    }
    const SceneView scene = current_scene(state);
    if (scene.tlas == VK_NULL_HANDLE || scene.geometry == VK_NULL_HANDLE) {
        return TraceResult::kNoScene;
    }
    if (rays.empty()) {
        return TraceResult::kTraced;
    }
    ReflectionState& own = reflections();
    std::string error;
    if (own.surface == VK_NULL_HANDLE) {
        if (!ensure_layouts(state, &error)) {
            get_log("vulkan: rt_reflections: the check's trace couldn't be made (%s)", error.c_str());
            return TraceResult::kFailed;
        }
        own.surface = make_compute(state.context.device(), own.surface_layout,
                                   compute_source(kSurfaceBody, false, false), &error);
        if (own.surface == VK_NULL_HANDLE) {
            get_log("vulkan: rt_reflections: the check's trace couldn't be made (%s)", error.c_str());
            return TraceResult::kFailed;
        }
    }
    // the frame's work (the TLAS's build among it) run first; the table stays the current frame's
    if (!finish_work(state)) {
        return TraceResult::kFailed;
    }
    DeviceBuffer ray_buffer;
    DeviceBuffer hit_buffer;
    const VkDeviceSize ray_bytes = rays.size() * sizeof(PackedSurfaceRay);
    const VkDeviceSize hit_bytes = rays.size() * sizeof(PackedSurfaceHit);
    if (!state.memory.create_buffer(ray_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferPlace::kUpload, &ray_buffer) ||
        !state.memory.create_buffer(hit_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferPlace::kReadBack,
                                    &hit_buffer) ||
        ray_buffer.mapped == nullptr || hit_buffer.mapped == nullptr) {
        state.memory.destroy_buffer(&ray_buffer);
        state.memory.destroy_buffer(&hit_buffer);
        return TraceResult::kFailed;
    }
    {
        std::vector<PackedSurfaceRay> packed(rays.size());
        for (std::size_t i = 0; i < rays.size(); ++i) {
            const SurfaceRay& ray = core::at(rays, i);
            core::at(packed, i) = {.origin_t_max = {ray.origin.at(0), ray.origin.at(1), ray.origin.at(2), ray.t_max},
                                   .direction = {ray.direction.at(0), ray.direction.at(1), ray.direction.at(2), 0.0F},
                                   .mask = {ray.cull_mask, 0, 0, 0}};
        }
        std::memcpy(ray_buffer.mapped, packed.data(), ray_bytes);
        state.memory.flush(ray_buffer, 0, ray_bytes);
    }
    const SceneView now = current_scene(state);
    const VkWriteDescriptorSetAccelerationStructureKHR structure{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &now.tlas};
    const VkDescriptorBufferInfo ray_info{.buffer = ray_buffer.buffer, .offset = 0, .range = ray_bytes};
    const VkDescriptorBufferInfo hit_info{.buffer = hit_buffer.buffer, .offset = 0, .range = hit_bytes};
    const VkDescriptorBufferInfo geometry_info{.buffer = now.geometry, .offset = 0, .range = now.geometry_bytes};
    std::array<VkWriteDescriptorSet, 4> writes{};
    for (VkWriteDescriptorSet& one : writes) {
        one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        one.descriptorCount = 1;
        one.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    writes.at(0).dstBinding = kBindingScene;
    writes.at(0).descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    writes.at(0).pNext = &structure;
    writes.at(1).dstBinding = kBindingRays;
    writes.at(1).pBufferInfo = &ray_info;
    writes.at(2).dstBinding = kBindingHits;
    writes.at(2).pBufferInfo = &hit_info;
    writes.at(3).dstBinding = kBindingGeometry;
    writes.at(3).pBufferInfo = &geometry_info;
    const auto count = static_cast<uint32_t>(rays.size());
    const VkPipelineLayout layout = own.surface_layout;
    const VkPipeline pipeline = own.surface;
    const bool ran = state.memory.submit_now([&](VkCommandBuffer commands) {
        const VkMemoryBarrier before{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                     .pNext = nullptr,
                                     .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
                                     .dstAccessMask = VK_ACCESS_SHADER_READ_BIT};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &before, 0,
                             nullptr, 0, nullptr);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0,
                                  static_cast<uint32_t>(writes.size()), writes.data());
        vkCmdPushConstants(commands, layout, kStages, 0, sizeof(count), &count);
        vkCmdDispatch(commands, (count + kSurfaceGroup - 1) / kSurfaceGroup, 1, 1);
        const VkMemoryBarrier after{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                    .pNext = nullptr,
                                    .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &after, 0,
                             nullptr, 0, nullptr);
    });
    if (ran) {
        vmaInvalidateAllocation(state.memory.allocator(), hit_buffer.allocation, 0, VK_WHOLE_SIZE);
        std::vector<PackedSurfaceHit> packed(rays.size());
        std::memcpy(packed.data(), hit_buffer.mapped, hit_bytes);
        hits->reserve(packed.size());
        for (const PackedSurfaceHit& each : packed) {
            hits->push_back({.hit = (each.flags & kSurfaceHitFlag) != 0,
                             .live = (each.flags & kSurfaceLiveFlag) != 0,
                             .t = each.position_t.at(3),
                             .instance = each.instance,
                             .primitive = each.primitive,
                             .material = each.material,
                             .geometry_flags = each.flags & kGeometryFlagMask,
                             .barycentrics = each.barycentrics,
                             .uv = each.uv,
                             .colour = each.colour,
                             .position = {each.position_t.at(0), each.position_t.at(1), each.position_t.at(2)}});
        }
    }
    state.memory.destroy_buffer(&ray_buffer);
    state.memory.destroy_buffer(&hit_buffer);
    return ran ? TraceResult::kTraced : TraceResult::kFailed;
}

void release_rt_reflections(Backend& state)
{
    ReflectionState& own = reflections();
    const VkDevice device = state.context.device();
    for (const std::unique_ptr<ViewSlot>& slot : own.slots) {
        state.memory.destroy_image(&slot->reflection);
        state.memory.destroy_image(&slot->base);
    }
    own.slots.clear();
    if (device != nullptr) {
        for (const ApplyPipeline& made : own.applies) {
            vkDestroyPipeline(device, made.pipeline, nullptr);
        }
        for (const VkPipeline pipeline : {core::at(own.trace, 0), core::at(own.trace, 1), core::at(own.trace, 2),
                                          core::at(own.trace, 3), core::at(own.trace_wet, 0),
                                          core::at(own.trace_wet, 1), own.surface, core::at(own.trace_listed, 0),
                                          core::at(own.trace_listed, 1), core::at(own.trace_listed, 2),
                                          core::at(own.trace_listed, 3), core::at(own.trace_listed, 4),
                                          core::at(own.trace_listed, 5)}) {
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
            }
        }
        if (own.vertex != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device, own.vertex, nullptr);
        }
        for (const VkPipelineLayout layout : {own.layout, own.surface_layout}) {
            if (layout != VK_NULL_HANDLE) {
                vkDestroyPipelineLayout(device, layout, nullptr);
            }
        }
        if (own.set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.set_layout, nullptr);
        }
        if (own.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, own.sampler, nullptr);
        }
    }
    own.applies.clear();
    own.trace = {};
    own.trace_wet = {};
    own.wet_failed = false;
    own.wet_error.clear();
    own.surface = VK_NULL_HANDLE;
    own.vertex = VK_NULL_HANDLE;
    own.layout = VK_NULL_HANDLE;
    own.surface_layout = VK_NULL_HANDLE;
    own.set_layout = VK_NULL_HANDLE;
    own.material_layout = VK_NULL_HANDLE;
    own.sampler = VK_NULL_HANDLE;
    own.failed = false;
}

} // namespace render::vulkan
