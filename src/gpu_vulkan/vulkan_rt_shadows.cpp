// NOT ORIGINAL - ray-traced sun shadows (vulkan_rt_shadows.h; docs/design/vulkan.md, R4).
#include "gpu_vulkan/vulkan_rt_shadows.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sun.h"
#include "engine/sys/frame_blend.h"
#include "gpu_vulkan/glsl_compiler.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_cel_draw.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "gpu_vulkan/vulkan_rt_materials.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_rt_sky_pass.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

// The once-only reports' keys (Backend::reported).
constexpr uint64_t kReportNoRayTracing = 0x52340001U;
constexpr uint64_t kReportNoScene = 0x52340002U;
constexpr uint64_t kReportTargets = 0x52340004U;
constexpr uint64_t kReportPipeline = 0x52340005U;
constexpr uint64_t kReportFirstPass = 0x52340006U;
constexpr uint64_t kReportAlphaPipeline = 0x52340007U;

constexpr unsigned kMaxRays = 16;
// (round RR4) the disc's samples a pixel a frame where Ray Reconstruction denoises the view: its pattern is new every
// frame and Ray Reconstruction averages it, so one covers the disc - once there are frames to average: for the first
// kSunSettleFrames after a cut (frame_blend::cuts, the signal that throws the upscaler's history away) the setting's
// samples (a wide penumbra showed one sample's grain for two frames after a camera jump, and matched four from the
// fourth to the eighth)
constexpr uint32_t kSunSamplesDenoised = 1;
constexpr uint64_t kSunSettleFrames = 8;
// ... and the frames a pixel's pattern runs before it repeats (its index beside the mask's 8 bits: 24 bits)
constexpr uint64_t kSunPatternFrames = 0xFFFFFEU;
constexpr double kDegreesToRadians = 3.14159265358979323846 / 180.0;
constexpr std::size_t kMatrixSide = 4;
constexpr std::size_t kMatrixFloats = kMatrixSide * kMatrixSide;
constexpr std::size_t kPushConstantBytes = 128; // (the space every Vulkan device has)
constexpr uint32_t kBindingGeometry = 3;        // (added for the alpha-tested casters) the frame's geometry table
// (added by the freeze audit: the clouds' shadow as the sun's visibility - vulkan_rt_sky_pass.h CloudShadowMap) the
// map's place and light (a uniform block from the ring), and the map
constexpr uint32_t kBindingClouds = 4;
constexpr uint32_t kBindingCloudMap = 5;
constexpr uint32_t kMaterialSet = 1;
constexpr double kSingular = 1e-300;            // a pivot this small: the matrix can't be inverted

// The full-screen triangle (three vertices, no buffers).
constexpr const char* kVertexSource = R"(#version 460
void main()
{
    vec2 at = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
}
)";

// The fragment shader: written to the colour target with a multiplying blend (colour x the output's rgb). PER_SAMPLE
// and MULTISAMPLED are defined before it as the variant needs.
constexpr const char* kFragmentBody = R"(
#ifdef MULTISAMPLED
layout(set = 0, binding = 1) uniform sampler2DMS u_depth;
#else
layout(set = 0, binding = 1) uniform sampler2D u_depth;
#endif
layout(push_constant) uniform Pass {
    mat4 to_world;  // (pixel x, pixel y, depth, 1) -> world, homogeneous
    ivec4 rect;     // the viewport: x, y, width, height
    vec4 to_light;  // xyz: toward the light (normalised); w: the direct light's share on a pixel without a light store
    vec4 shape;     // x: tan of the light's angular radius (0: its centre alone); y: samples a pixel; z, w:
                    // (SURFACE_INPUTS) the primary surfaces' address
    vec4 camera;    // xyz: the camera's position; w: the instance mask's bits (the low 8), above them the frame's
                    // index for the pixel's pattern (0: the same every frame)
} pc;
layout(location = 0) out vec4 o_factor;
#ifdef SURFACE_INPUTS
// (round RR4 - vulkan_restir_di.h view_primary_surfaces) the view's primary surfaces: SHARED_ROWS rows a pixel, row-major
// in the view's rectangle - the pixel's face and whether it is an object's are read from them
layout(buffer_reference, buffer_reference_align = 16, scalar) readonly buffer PrimaryRows { vec4 rows[]; };
#endif
#ifdef CLOUDS
// (the freeze audit) the clouds' shadow map's place and light (vulkan_rt_sky_pass.h CloudShadowMap); the map itself is
// cloud_map_glsl's u_cloud_map (binding 5)
layout(std140, set = 0, binding = 4) uniform Clouds {
    vec4 place;
    vec4 light;
} u_clouds;
#endif

// The share of the sun's light the clouds let through to `at` (1: no clouds, or no map this frame) - the sun's
// visibility, as a blocker's is: only the direct light it brings drops, the sky's and the lamps' stay.
float clouds_through(vec3 at)
{
#ifdef CLOUDS
    return cloud_map_kept(at, u_clouds.place, u_clouds.light);
#else
    return 1.0;
#endif
}

float depth_at(ivec2 p)
{
#if defined(PER_SAMPLE)
    return texelFetch(u_depth, p, gl_SampleID).r;
#else
    return texelFetch(u_depth, p, 0).r;
#endif
}

vec3 world_at(ivec2 p, float d)
{
    vec4 w = pc.to_world * vec4(vec2(p), d, 1.0);
    return w.xyz / w.w;
}

// The surface's step to the next pixel along `step`: toward the neighbour whose depth is nearer this pixel's (so a
// silhouette's other side isn't taken), zero when neither neighbour is inside the viewport.
vec3 surface_step(ivec2 p, float d, vec3 here, ivec2 step)
{
    ivec2 low = pc.rect.xy;
    ivec2 high = pc.rect.xy + pc.rect.zw - ivec2(1);
    ivec2 ahead = p + step;
    ivec2 behind = p - step;
    bool ahead_in = all(greaterThanEqual(ahead, low)) && all(lessThanEqual(ahead, high));
    bool behind_in = all(greaterThanEqual(behind, low)) && all(lessThanEqual(behind, high));
    float d_ahead = ahead_in ? depth_at(ahead) : 2.0;
    float d_behind = behind_in ? depth_at(behind) : 2.0;
    if (!ahead_in && !behind_in) {
        return vec3(0.0);
    }
    if (ahead_in && (!behind_in || abs(d_ahead - d) <= abs(d_behind - d))) {
        return world_at(ahead, d_ahead) - here;
    }
    return here - world_at(behind, d_behind);
}

const uint OBJECTS_MASK = 0x02u; // (kMaskObjects: the skater, peds, vehicles)
const float RAY_LENGTH = 1.0e6;  // (world units: further than any level's far plane)

float blocked_by(uint mask, vec3 origin, vec3 face, vec3 direction)
{
    if (mask == 0u) {
        return 0.0;
    }
#ifdef ALPHA_TESTED
    // (added for the alpha-tested casters - a cannon's spoked wheels, railings, foliage: instance mask 0x04) the one
    // lighting path's ray test (vulkan_rt_scene.h cutout_rays_glsl): light goes through their holes
    // (round PT-B) and the seen-through surfaces by their share (vulkan_rt_scene.h ray_light: the one light ray)
    return 1.0 - ray_light_share_leaving(mask, origin, face, direction, RAY_LENGTH);
#else
    rayQueryEXT query;
    // (round GLAZING: the light file's seals - 0x10 - block the light with the world's surfaces)
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT,
                          (mask & 0x05u) != 0u ? mask | 0x10u : mask, origin, 0.0, direction, RAY_LENGTH);
    while (rayQueryProceedEXT(query)) {
    }
    return rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 0.0 : 1.0;
#endif
}

// (round RR4) The sun's visibility at a point the eye sees - the one estimate of it. Its directions are spread over the
// light's disc by the light list's cone sampler (rt_path.h path_cone_direction, uniform over the disc: the one the lamps'
// and the paths' disc samples use), stratified in radius and turned by the golden angle; each is ONE light ray against
// everything that casts there (blocked_by: the world, the objects, the cut-outs by their texels, the seen-through by
// their share). The pixel's pattern is its own (interleaved gradient noise, Jimenez 2014) and - pc.camera.w's upper
// bits, the frame's index - new every frame where what follows integrates over time (Ray Reconstruction, a temporal
// upscaler: the noise is theirs to average, so one sample a frame converges on the whole disc), the same every frame
// where nothing does (index 0: a still dither of pc.shape.y samples). Before, a spiral fixed on the screen, never moved
// in time - under Ray Reconstruction a pattern it could not average, hidden by four samples -, and every sample two
// rays (the world's casters, the objects') with two walks of the seen-through surfaces each.
// (round RR4 - rt_brdf.h smooth_lift) `smooth_lift`: the smooth surface's height over the point's triangle - a ray
// toward a direction below the triangle's plane starts there (brdf_ray_start).
float sun_seen(uint casters, vec3 origin, vec3 face, float smooth_lift, vec3 light, ivec2 p)
{
    if (pc.shape.x <= 0.0) {
        return 1.0 - blocked_by(casters, brdf_ray_start(origin, face, smooth_lift, light), face, light); // (a point light: its centre)
    }
    uint samples = max(uint(pc.shape.y), 1u);
    uint frame = floatBitsToUint(pc.camera.w) >> 8;
    float cos_most = inversesqrt(1.0 + pc.shape.x * pc.shape.x);
    vec2 moved = vec2(p) + 5.588238 * float(frame & 63u);
    float turn = fract(52.9829189 * fract(dot(moved, vec2(0.06711056, 0.00583715))));
    float lift = 0.5;
    if (frame != 0u) {
        uint rng = path_sequence_start(uint(p.x), uint(p.y), frame, 0x53554E31u);
        lift = path_next(rng);
    }
    float sum = 0.0;
    for (uint i = 0u; i < samples; ++i) {
        vec3 toward = path_to_world(light, path_cone_direction(cos_most, (float(i) + lift) / float(samples),
                                                               fract(turn + float(i) * 0.381966011)));
        sum += 1.0 - blocked_by(casters, brdf_ray_start(origin, face, smooth_lift, toward), face, toward);
    }
    return sum / float(samples);
}

#ifndef SURFACE_INPUTS
// (added for the skater's shadow) Whether the pixel shows an object - a ray from the camera through it against the
// objects alone ends where the depth does. (A view lit per surface reads it from its primary surfaces: round RR4.) (the one lighting path - the objects' shadows) With its object's lights
// (vulkan_rt_scene.h hit_object_light: the game's lights it was drawn with) `lit` is true, `all` the light it takes
// here and `key` the key light's part of it - the direct light, the one the sun's shadow takes away; `normal` the
// depth's, for a mesh without normals of its own.
bool on_object(vec3 here, vec3 to_camera, float distance, vec3 normal, out bool lit, out vec3 all, out vec3 key,
               out bool linear)
{
    lit = false;
    linear = false;
    all = vec3(0.0);
    key = vec3(0.0);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsOpaqueEXT, OBJECTS_MASK, pc.camera.xyz, 0.0,
                          -to_camera / max(distance, 1e-6), distance * 1.02 + 2.0);
    while (rayQueryProceedEXT(query)) {
    }
    bool hit = rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT &&
               rayQueryGetIntersectionTEXT(query, true) >= distance - (2.0 + 0.02 * distance);
#ifdef ALPHA_TESTED
    ObjectLight light;
    uint instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
    if (hit && hit_object_light(instance, light)) {
        vec3 own;
        if (hit_normal(instance, rayQueryGetIntersectionPrimitiveIndexEXT(query, true),
                       rayQueryGetIntersectionBarycentricsEXT(query, true), own) && dot(own, own) > 1e-12) {
            normal = normalize(mat3(rayQueryGetIntersectionObjectToWorldEXT(query, true)) * own);
        }
        lit = true;
        linear = light.linear;
        all = object_light_with(light, normal, 1.0);
        key = all - object_light_with(light, normal, 0.0);
    }
#endif
    return hit;
}
#endif

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    float d = depth_at(p);
    if (d >= 1.0) {
        o_factor = vec4(1.0); // (the sky, or nothing drawn)
        return;
    }
    vec3 here = world_at(p, d);
    vec3 to_camera = pc.camera.xyz - here;
    float distance = length(to_camera);
    uint mask = floatBitsToUint(pc.camera.w) & 0xFFu;
#ifdef SURFACE_INPUTS
    // (round RR4) a view lit per surface: the pixel's surface is the one the view's primary pass found (the camera ray's
    // drawn triangle at the depth's point, the depth's own surface where none is traced) - its face, and whether it is
    // an object's. Before, this pass asked the scene twice more a pixel: for the triangle at the depth's point
    // (camera_face) and for an object there (on_object).
    PrimaryRows found = PrimaryRows(uvec2(floatBitsToUint(pc.shape.z), floatBitsToUint(pc.shape.w)));
    // (kept inside the view: a view an odd number of pixels high or wide has its last row's or column's 2 x 2 quads reach a
    // pixel past it, run as helper invocations - their reads through a buffer's address are real ones. Past the last row
    // that was past the buffer's end: the device was lost - the level editor's 2560 x 1369 window)
    ivec2 local = clamp(p - pc.rect.xy, ivec2(0), pc.rect.zw - 1);
    uint row = (uint(local.y) * uint(pc.rect.z) + uint(local.x)) * SHARED_ROWS;
    if (!(found.rows[row].w > 0.5)) {
        o_factor = vec4(1.0, pc.to_light.w, 1.0, 1.0); // (no surface found: nothing the visibility is read for)
        return;
    }
    vec4 face = found.rows[row + 2u];
    vec3 normal = face.xyz;
    // (round RR4) the normal the surface is shaded by, and its smooth surface's height over the triangle (the first
    // row's w: 1 + it) - the light is in front of the surface where it is in front of this normal
    vec3 shaded = found.rows[row + 1u].xyz;
    float smooth_lift = max(found.rows[row].w - 1.0, 0.0);
    bool object_pixel = (floatBitsToUint(face.w) & 1u) != 0u;
    vec3 point = found.rows[row].xyz;
    bool point_traced = found.rows[row + 3u].w == 1.0; // (kSharedPrimaryTraced: on a triangle of the rays' scene)
#else
    vec3 point = here;
    bool point_traced = false;
    // (round SHEETS - vulkan_rt_scene.h camera_face) the surface's own face: the triangle the camera ray meets at the
    // depth's point; the neighbouring depths' only where no traced triangle lies there (ReSTIR DI's primary's rule) - and
    // in the variant without the geometry table (the checks' own scenes)
    vec3 normal;
#ifdef ALPHA_TESTED
    if (!camera_face(pc.camera.xyz, here, normal))
#endif
    {
        normal = cross(surface_step(p, d, here, ivec2(1, 0)), surface_step(p, d, here, ivec2(0, 1)));
        float normal_length = length(normal);
        normal = normal_length > 1e-20 ? normal / normal_length : to_camera / max(distance, 1e-6);
        if (dot(normal, to_camera) < 0.0) {
            normal = -normal;
        }
    }
    bool object_lit;
    vec3 object_all;
    vec3 object_key;
    bool object_linear;
    bool object_pixel = on_object(here, to_camera, distance, normal, object_lit, object_all, object_key, object_linear);
    vec3 shaded = normal; // (a view not lit per surface: the triangle's own is all that is known)
    float smooth_lift = 0.0;
#endif
    // (added for the skater's shadow) An object casts onto the world, not onto itself or another object (its low-poly
    // body traced against itself drew blotches over the skater): an object's pixel receives the world's shadows only.
    uint casters = object_pixel ? mask & ~OBJECTS_MASK : mask;
    vec3 light = pc.to_light.xyz;
    float seen = 0.0; // (facing away from the light: in its own shadow)
    // (added for the skater's look) An object's pixel is never put in its own shadow by facing away from the light:
    // the depth's normal is its triangle's, flat, so the test shaded the skater's smooth body triangle by triangle
    // (dark facets over the shirt and arms); the game's own lighting already darkens its side away from the lights.
    // (round RR4) The world's pixel: by the normal it is shaded with, not its triangle's - a smooth world mesh (a
    // barrel, a pipe's rounded edge) went dark triangle by triangle at its terminator as the skater had; a light behind
    // the triangle's plane and in front of that normal is the ray's to answer, from the smooth surface (sun_seen).
    if (object_pixel || dot(shaded, light) > 0.0) {
        // (round RR4) the ray's start: the rule every light ray from a seen point takes (vulkan_light_list.h
        // local_light_origin - back along the eye's ray, which is known free, until it stands clear of the surface), clear
        // by the point's own error. In a view lit per surface the point is the primary surfaces': on a traced triangle it
        // is exact in the rays' scene - the lamps' rays' offset (local_light_offset). The depth's point (a surface drawn
        // without a traced copy; a view not lit per surface) carries the depth's precision, falling with distance, and
        // the drawn surface's distance from the traced one: a unit and more, as before. Before, every pixel took the
        // depth's point and its offset: a caster within a unit of the surface cast nothing, and a contact shadow began a
        // unit from the contact.
        vec3 to_eye = to_camera / max(distance, 1e-6);
        float clear = point_traced ? local_light_offset(point) : 1.0 + distance * 0.0005 + distance * distance * 6e-8;
        float facing = dot(normal, to_eye);
        vec3 origin = point + (facing > 0.0 ? to_eye / max(facing, 0.25) : normal) * clear;
        seen = sun_seen(casters, origin, normal, smooth_lift, light, p);
    }
    // (lighting round A - one shadow model, docs/design/vulkan.md "Each light counted once") The sun's visibility at
    // the pixel - its casters' and the clouds' share - takes the place of what its light was made
    // with. A relit world pixel's light's parts are known (the light store): its colour was written with the vertex's
    // own visibility (`seen`), which the pixel's own replaces - the lamps, the sky and the bounce untouched.
    float visible = seen * clouds_through(here);
#ifdef SURFACE_INPUTS
    // (round V - vulkan_surface_light.h) the pixel's surface lit with its visibility itself: the visibility, the direct
    // light's share (for a colour lit already), the indirect light's visibility left for the occlusion, made here
    o_factor = vec4(visible, pc.to_light.w, 1.0, 1.0);
#else
    if (object_lit) {
        // (the one lighting path - the objects' shadows) an object's pixel loses only what its key light - the direct
        // light - brings here, as a relit world pixel loses only its direct light: its ambient, its fill and the
        // level's lamps stay (the device's lighting held to 1, as Direct3D's is). Before, the whole pixel was
        // multiplied, so a skater in a building's or a cloud's shadow went black. (Lighting round A: the sun's whole
        // visibility - no strength.)
        // (round O: an object lit by the one light - linear light, nothing held to 1 - the ratio is the linear factor
        // itself)
        vec3 most = object_linear ? vec3(65504.0) : vec3(1.0);
        vec3 before = min(object_all, most);
        vec3 after = min(max(object_all - object_key * (1.0 - visible), vec3(0.0)), most);
        vec3 factor = mix(vec3(1.0), after / max(before, vec3(1e-4)), greaterThan(before, vec3(1e-4)));
        o_factor = vec4(object_linear ? factor : linear_from_display(clamp(factor, 0.0, 2.0)), 1.0); // (round F: as above)
        return;
    }
    // Every other lit pixel (an object whose lights aren't known, a world vertex the game animates): its direct light's
    // share of its light (pc.to_light.w: the lighting state's - rt_daylight.h direct_share_now) is what the sun's
    // visibility takes away.
    o_factor = vec4(vec3(1.0 - pc.to_light.w * (1.0 - visible)), 1.0); // (a share of linear light: round F)
#endif
}
)";

// The push constants, as the fragment shader's block lays them out.
struct PassConstants {
    std::array<float, kMatrixFloats> to_world{}; // column-major (GLSL's mat4)
    std::array<int32_t, 4> rect{};
    std::array<float, 4> to_light{};
    std::array<float, 4> shape{};
    std::array<float, 4> camera{};
};
static_assert(sizeof(PassConstants) == kPushConstantBytes,"Vulkan's guaranteed push-constant space");

// A pipeline for a colour format and sample count.
struct PassPipeline {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool per_sample = false;
    bool alpha = false; // (added for the alpha-tested casters) the ALPHA_TESTED variant: alpha_layout's
    bool clouds = false; // (the freeze audit) the CLOUDS variant: the clouds' shadow map read
    bool inputs = false; // (round V) the SURFACE_INPUTS variant: the visibility written into the surface's inputs
    VkPipeline pipeline = VK_NULL_HANDLE;
};

struct ShadowState {
    RtShadowSettings settings;
    VkAccelerationStructureKHR scene = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    // (added for the alpha-tested casters) set 0 with the frame's geometry table at binding 3, and the material table's
    // set 1 (its layout when made: none while the device has no table - the pass then traces the opaque casters alone)
    VkDescriptorSetLayout alpha_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout alpha_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout material_layout = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkShaderModule vertex = VK_NULL_HANDLE;
    std::vector<PassPipeline> pipelines;
    bool failed = false; // the shaders or layouts couldn't be made (not tried again)
    uint64_t passes = 0;
    // (round RR4) the last cut this pass saw (frame_blend::cuts) and the frame it saw it in: rt_sun_samples' "frames
    // since the cut"; none seen yet counts as one (the first frames of a device have no history either)
    bool cut_known = false;
    uint64_t cuts_seen = 0;
    uint64_t cut_serial = 0;
};

ShadowState& shadows()
{
    static ShadowState state;
    return state;
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

// The listener rt_scene tells when a view's opaque world is drawn.
class ShadowListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kShadows; }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            record_rt_shadow_pass(state, view);
        }
    }
};

ShadowListener& listener()
{
    static ShadowListener instance;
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

// The layouts, the sampler and the vertex shader (once).
bool ensure_layouts(Backend& state, std::string* error)
{
    ShadowState& own = shadows();
    if (own.layout != VK_NULL_HANDLE) {
        return true;
    }
    const VkDevice device = state.context.device();
    const std::array<VkDescriptorSetLayoutBinding, 4> bindings{{
        {.binding = 0,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
         .pImmutableSamplers = nullptr},
        {.binding = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
         .pImmutableSamplers = nullptr},
        // (the freeze audit) the clouds' shadow map's block and the map (pushed only for the CLOUDS variant)
        {.binding = kBindingClouds,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
         .pImmutableSamplers = nullptr},
        {.binding = kBindingCloudMap,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
         .pImmutableSamplers = nullptr},
    }};
    const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                   .pNext = nullptr,
                                                   .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                   .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                   .pBindings = bindings.data()};
    const VkPushConstantRange constants{
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = 0, .size = sizeof(PassConstants)};
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = VK_FILTER_NEAREST;
    sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.maxLod = 0.0F;
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.set_layout) != VK_SUCCESS ||
        vkCreateSampler(device, &sampler_info, nullptr, &own.sampler) != VK_SUCCESS) {
        *error = "the descriptor layout or the sampler";
        return false;
    }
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
    // (added for the alpha-tested casters) the same + the geometry table, and the material table's set
    own.material_layout = state.materials.layout();
    if (own.material_layout != VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, 5> alpha_bindings{};
        std::copy(bindings.begin(), bindings.end(), alpha_bindings.begin());
        alpha_bindings.back() = {.binding = kBindingGeometry,
                                 .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                 .descriptorCount = 1,
                                 .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                 .pImmutableSamplers = nullptr};
        const VkDescriptorSetLayoutCreateInfo alpha_set_info{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
            .bindingCount = static_cast<uint32_t>(alpha_bindings.size()),
            .pBindings = alpha_bindings.data()};
        if (vkCreateDescriptorSetLayout(device, &alpha_set_info, nullptr, &own.alpha_set_layout) != VK_SUCCESS) {
            own.alpha_set_layout = VK_NULL_HANDLE;
            own.material_layout = VK_NULL_HANDLE;
        } else {
            const std::array<VkDescriptorSetLayout, 2> both{own.alpha_set_layout, own.material_layout};
            const VkPipelineLayoutCreateInfo alpha_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                        .pNext = nullptr,
                                                        .flags = 0,
                                                        .setLayoutCount = static_cast<uint32_t>(both.size()),
                                                        .pSetLayouts = both.data(),
                                                        .pushConstantRangeCount = 1,
                                                        .pPushConstantRanges = &constants};
            if (vkCreatePipelineLayout(device, &alpha_info, nullptr, &own.alpha_layout) != VK_SUCCESS) {
                own.alpha_layout = VK_NULL_HANDLE;
                own.material_layout = VK_NULL_HANDLE;
            }
        }
    }
    own.vertex = make_module(device, RtShaderStage::kVertex, kVertexSource, error);
    return own.vertex != VK_NULL_HANDLE;
}

// The pipeline for a colour target (made on first use).
VkPipeline pass_pipeline(Backend& state, VkFormat format, VkSampleCountFlagBits samples, bool alpha, bool clouds,
                         bool inputs, std::string* error)
{
    ShadowState& own = shadows();
    const bool multisampled = samples != VK_SAMPLE_COUNT_1_BIT;
    const bool per_sample = multisampled && state.context.enabled_features().sampleRateShading == VK_TRUE;
    for (const PassPipeline& made : own.pipelines) {
        if (made.format == format && made.samples == samples && made.per_sample == per_sample && made.alpha == alpha &&
            made.clouds == clouds && made.inputs == inputs) {
            return made.pipeline;
        }
    }
    if (!ensure_layouts(state, error)) {
        return VK_NULL_HANDLE;
    }
    if (alpha && own.alpha_layout == VK_NULL_HANDLE) {
        *error = "no layout for the alpha-tested casters";
        return VK_NULL_HANDLE;
    }
    const VkDevice device = state.context.device();
    std::string source = "#version 460\n";
    if (multisampled) {
        source += "#define MULTISAMPLED\n";
    }
    if (per_sample) {
        source += "#define PER_SAMPLE\n";
    }
    source += "#extension GL_EXT_ray_query : require\n";
    source += "layout(set = 0, binding = 0) uniform accelerationStructureEXT u_scene;\n";
    if (alpha) {
        // (added for the alpha-tested casters) the material table (set 1) and the frame's geometry table (binding 3)
        source += "#define ALPHA_TESTED\n#define THUG2_MATERIAL_SET 1\n";
        source += material_glsl();
        source += "#define THUG2_GEOMETRY_SET 0\n#define THUG2_GEOMETRY_BINDING 3\n";
        source += scene_geometry_glsl();
        source += cutout_rays_glsl(); // (the one lighting path's ray test)
    }
    if (clouds) { // (the freeze audit: the clouds' shadow as the sun's visibility)
        source += "#define CLOUDS\n";
        source += cloud_map_glsl(kBindingCloudMap);
    }
    if (inputs) { // (round V: into the surface's light inputs - vulkan_surface_light.h)
        source += "#define SURFACE_INPUTS\n#define SHARED_ROWS " + std::to_string(kSharedSurfaceRows) + "u\n";
        source += "#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n"
                  "#extension GL_EXT_scalar_block_layout : require\n";
    }
    source += rt::kDisplayTransferGlsl; // (round F)
    source += rt::brdf::brdf_glsl();     // (round RR4: the disc's sampler - rt_path.h path_cone_direction, after the
    source += rt::path::kPathGlsl;       // BRDF's names it is written with)
    source += local_light_offset_glsl(); // (... and the light rays' start: local_light_origin)
    source += kFragmentBody;
    const VkShaderModule fragment = make_module(device, RtShaderStage::kFragment, source, error);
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
        .sampleShadingEnable = per_sample ? VK_TRUE : VK_FALSE,
        .minSampleShading = 1.0F,
        .pSampleMask = nullptr,
        .alphaToCoverageEnable = VK_FALSE,
        .alphaToOneEnable = VK_FALSE};
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    // colour x the factor: (dst x src) + (dst x 0); alpha kept
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    // (the light energy audit) colour x 2 x the output: a relit world pixel's own visibility may lighten what its vertices'
    // shade darkened (the shader writes half the factor)
    // (round F: colour x the factor, unclamped on the float frame - was 2 x colour x factor, a factor halved to fit 8 bits)
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    if (inputs) { // (round V: the inputs written as they are)
        blend.blendEnable = VK_FALSE;
        blend.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
    }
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
    info.layout = alpha ? own.alpha_layout : own.layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult made = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, fragment, nullptr);
    if (made != VK_SUCCESS) {
        *error = "vkCreateGraphicsPipelines failed";
        return VK_NULL_HANDLE;
    }
    own.pipelines.push_back(
        {.format = format, .samples = samples, .per_sample = per_sample, .alpha = alpha, .clouds = clouds,
         .inputs = inputs, .pipeline = pipeline});
    return pipeline;
}

// The image a surface draws into (a texture's level 0, a render target's, a depth surface's).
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

using Matrix = std::array<std::array<double, kMatrixSide>, kMatrixSide>;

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

Matrix multiply(const Matrix& a, const Matrix& b)
{
    Matrix product{};
    for (std::size_t row = 0; row < kMatrixSide; ++row) {
        for (std::size_t column = 0; column < kMatrixSide; ++column) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kMatrixSide; ++k) {
                sum += core::at(core::at(a, row), k) * core::at(core::at(b, k), column);
            }
            core::at(core::at(product, row), column) = sum;
        }
    }
    return product;
}

// The matrix (column vectors) that takes (pixel x, pixel y, depth, 1) to world space: Direct3D 9's pixel centres are
// at whole coordinates (the Gpu's draws shift Vulkan's half a pixel to match), y down; the viewport's depth range
// mapped back to 0 - 1; then the inverse of view x projection (their product transposed: Direct3D's row vectors).
bool pixel_to_world(const rt::ViewDrawn& view, Matrix* out)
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
    Matrix clip_from_world{}; // column vectors
    for (std::size_t row = 0; row < kMatrixSide; ++row) {
        for (std::size_t column = 0; column < kMatrixSide; ++column) {
            core::at(core::at(clip_from_world, row), column) = core::at(core::at(view_projection, column), row);
        }
    }
    Matrix world_from_clip{};
    if (!invert(clip_from_world, &world_from_clip)) {
        return false;
    }
    const double x = core::at(view.rect, 0);
    const double y = core::at(view.rect, 1);
    const double width = std::max(1U, core::at(view.rect, 2));
    const double height = std::max(1U, core::at(view.rect, 3));
    const double near_z = core::at(view.depth_range, 0);
    const double depth_span = std::max(1e-6, static_cast<double>(core::at(view.depth_range, 1)) - near_z);
    const Matrix clip_from_pixel{{{2.0 / width, 0.0, 0.0, (-2.0 * x / width) - 1.0},
                                  {0.0, -2.0 / height, 0.0, (2.0 * y / height) + 1.0},
                                  {0.0, 0.0, 1.0 / depth_span, -near_z / depth_span},
                                  {0.0, 0.0, 0.0, 1.0}}};
    *out = multiply(world_from_clip, clip_from_pixel);
    return true;
}

// The frame record's directional lights logged when they change (toward each, its colour).
void log_lights()
{
    std::string text;
    for (const rt::Light& light : rt::frame_record().lights) {
        if (light.kind == rt::Light::Kind::kDirectional) {
            const auto [x, y, z] = light.direction;
            const auto [red, green, blue] = light.colour;
            text += text::format(" [toward %.3f %.3f %.3f colour %.2f %.2f %.2f]", -static_cast<double>(x),
                                 -static_cast<double>(y), -static_cast<double>(z), static_cast<double>(red),
                                 static_cast<double>(green), static_cast<double>(blue));
        }
    }
    static std::string last;
    if (!text.empty() && text != last) {
        last = text;
        get_log("vulkan: rt_shadows: the frame's directional lights:%s", text.c_str());
    }
}

// The sun the pass traces toward (changed by the scene's sun): rt_scene.h scene_sun - the console's `rt sun`, else
// [Graphics] rt_sun_source's (the game's sun where the level is relit by it, the baked sun, a fixed direction) - the one
// every effect lights by. Waiting: the level's baked sun not fitted yet; none: its bake shows no sun (indoors).
enum class Sun : uint8_t { kFound, kWaiting, kNoneBaked };
Sun sun_direction(std::array<float, 3>* to_light)
{
    log_lights();
    const rt::SceneSun sun = rt::scene_sun();
    rt::note_sun_used(rt::SunUser::kShadows, sun.found(), sun.toward);
    if (sun.found()) {
        *to_light = sun.toward;
        return Sun::kFound;
    }
    return sun.origin == rt::SunOrigin::kWaiting ? Sun::kWaiting : Sun::kNoneBaked;
}

} // namespace

void set_rt_shadow_settings(const RtShadowSettings& settings)
{
    RtShadowSettings kept = settings;
    kept.rays = std::clamp(kept.rays, 1U, kMaxRays);
    {
        const std::scoped_lock lock(backend().mutex);
        shadows().settings = kept;
    }
    if (!kept.on || !kept.objects) {
        rt::set_object_shadows_replaced(false); // (the objects' own shadows back)
    }
    if (kept.on) {
        rt::add_view_listener(&listener());
    } else {
        rt::remove_view_listener(&listener());
    }
}

RtShadowSettings rt_shadow_settings()
{
    const std::scoped_lock lock(backend().mutex);
    return shadows().settings;
}

void rt_shadows_set_scene(VkAccelerationStructureKHR tlas)
{
    const std::scoped_lock lock(backend().mutex);
    rt_shadows_set_scene_locked(tlas);
}

void rt_shadows_set_scene_locked(VkAccelerationStructureKHR tlas) { shadows().scene = tlas; }

VkImageUsageFlags rt_shadow_depth_usage(const Backend& state, VkFormat format)
{
    if (!shadows().settings.on || !state.context.ray_tracing_enabled()) {
        return 0;
    }
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(state.context.physical_device(), format, &properties);
    return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0 ? VK_IMAGE_USAGE_SAMPLED_BIT
                                                                                         : 0;
}

namespace {
bool record_pass(Backend& state, const rt::ViewDrawn& view);
} // namespace

bool record_rt_shadow_pass(Backend& state, const rt::ViewDrawn& view)
{
    // (added by cel shading, vulkan_cel_draw.h: while its draws trace the sun's shadows themselves, none here)
    const bool drawn = !cel_owns_shadows(state) && record_pass(state, view);
    // (added for the skater's shadow) while this pass casts the objects' shadows, their own (the skater's projected
    // one, the peds' blobs) are hidden; a view without a pass gives them back - but not while the baked sun is only
    // being fitted again (the world changed: a second or two without a pass), which flashed the original's shadow
    // back between two of ours
    std::array<float, 3> toward{};
    const bool refitting = shadows().settings.on && sun_direction(&toward) == Sun::kWaiting;
    rt::set_object_shadows_replaced(shadows().settings.objects &&
                                    (drawn || (refitting && rt::object_shadows_replaced())));
    return drawn;
}

namespace {
bool record_pass(Backend& state, const rt::ViewDrawn& view)
{
    ShadowState& own = shadows();
    if (!own.settings.on || own.failed) {
        return false;
    }
    if (!ray_tracing_running(state)) {
        if (first_report(state, kReportNoRayTracing)) {
            get_log("vulkan: rt_shadows=1 but ray tracing isn't enabled ([Graphics] ray_tracing=1, and a device with "
                    "VK_KHR_ray_query) - no ray-traced shadows");
        }
        return false;
    }
    if (own.scene == VK_NULL_HANDLE) {
        if (first_report(state, kReportNoScene)) {
            get_log("vulkan: rt_shadows: no acceleration structure for the scene yet - the shadow pass skipped");
        }
        return false;
    }
    std::array<float, 3> to_light{};
    const Sun sun = sun_direction(&to_light);
    if (sun != Sun::kFound) {
        // (no baked sun fitted yet - a new world gets it in its first frame, before it is drawn -, or a level whose bake shows
        // none: indoors, lit by its lamps - nothing to add; rt_record logs the fit)
        return false;
    }
    // (round V - vulkan_surface_light.h: a view lit per surface - the visibility into its light inputs, not over the
    // colour)
    const SurfaceInputs* const surface = surface_inputs(state);
    // (round RR4) ... and its pixels' surfaces are the view's primary surfaces (found here when this pass is the first to
    // ask this frame - before anything of this pass is bound)
    const SharedPrimary primary = surface != nullptr ? view_primary_surfaces(state, view) : SharedPrimary{};
    if (surface != nullptr && primary.address == 0) {
        return false; // (no primary surfaces: nothing lit by rays in this view)
    }
    Image* const colour = surface != nullptr ? surface->visibility : image_of_surface(core::at(state.targets, 0));
    Image* const depth = image_of_surface(state.depth);
    if (colour == nullptr || depth == nullptr || colour->attachment_view == VK_NULL_HANDLE ||
        (colour->aspect & VK_IMAGE_ASPECT_COLOR_BIT) == 0 || (depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) == 0 ||
        (depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0 || depth->view == VK_NULL_HANDLE ||
        depth->samples != colour->samples || depth->extent.width < colour->extent.width ||
        depth->extent.height < colour->extent.height) {
        if (first_report(state, kReportTargets)) {
            get_log("vulkan: rt_shadows: the bound targets can't be read (no samplable depth of the colour's size and "
                    "samples) - the shadow pass skipped there");
        }
        return false;
    }
    std::string error;
    // (added for the alpha-tested casters) traced with their alpha test where the frame's geometry table belongs to the
    // scene traced and the material table is there (the game's frames); otherwise the opaque casters alone, as before
    const SceneView frame_scene = current_scene(state);
    bool alpha = frame_scene.tlas == own.scene && frame_scene.geometry != VK_NULL_HANDLE && state.materials.ready() &&
                 state.materials.descriptor_set() != VK_NULL_HANDLE && state.materials.layout() != VK_NULL_HANDLE &&
                 (own.layout == VK_NULL_HANDLE || own.material_layout == state.materials.layout());
    // (the freeze audit) the clouds' shadow map made for this view (the sky pass's, at its opaque_drawn before this):
    // read as the sun's visibility - the sky pass leaves the clouds' shadows to this pass (rt_shadows_take_cloud_shadows)
    CloudShadowMap cloud{};
    const bool clouds = cloud_shadow_map(state, &cloud) && core::at(cloud.light, 3) > 0.0F;
    VkPipeline pipeline = pass_pipeline(state, colour->format, colour->samples, alpha, clouds, surface != nullptr, &error);
    if (pipeline == VK_NULL_HANDLE && alpha) {
        if (first_report(state, kReportAlphaPipeline)) {
            get_log("vulkan: rt_shadows: the alpha-tested casters' pass couldn't be made (%s) - the opaque casters only",
                    error.c_str());
        }
        alpha = false;
        pipeline = pass_pipeline(state, colour->format, colour->samples, false, clouds, surface != nullptr, &error);
    }
    Matrix to_world{};
    if (pipeline == VK_NULL_HANDLE) {
        own.failed = true;
        if (first_report(state, kReportPipeline)) {
            get_log("vulkan: rt_shadows: the pass couldn't be made (%s) - no ray-traced shadows", error.c_str());
        }
        return false;
    }
    if (!pixel_to_world(view, &to_world)) {
        return false;
    }
    // the viewport, inside the target
    const uint32_t left = std::min(core::at(view.rect, 0), colour->extent.width);
    const uint32_t top = std::min(core::at(view.rect, 1), colour->extent.height);
    const uint32_t width = std::min(core::at(view.rect, 2), colour->extent.width - left);
    const uint32_t height = std::min(core::at(view.rect, 3), colour->extent.height - top);
    if (width == 0 || height == 0) {
        return false;
    }

    PassConstants constants{};
    for (std::size_t column = 0; column < kMatrixSide; ++column) {
        for (std::size_t row = 0; row < kMatrixSide; ++row) {
            core::at(constants.to_world, (column * kMatrixSide) + row) =
                static_cast<float>(core::at(core::at(to_world, row), column));
        }
    }
    constants.rect = {static_cast<int32_t>(left), static_cast<int32_t>(top), static_cast<int32_t>(width),
                      static_cast<int32_t>(height)};
    if (surface != nullptr && primary.rect != constants.rect) {
        return false; // (the inputs are the target's size, as the primary surfaces' depth is: never)
    }
    // (added by the time of day - engine/gfx/rt_daylight.h) the shadows as strong as the sun's (or moon's) share of the
    // light at the clock's time: none at twilight
    const rt::DayLight day = rt::day_light();
    // (lighting round A - one shadow model: a pixel without a light store loses its direct light's share where the sun
    // doesn't reach it - round A2: the lighting state's one share, rt_daylight.h direct_share_now)
    const rt::BakedSun& own_sun = rt::baked_sun();
    const double own_elevation =
        std::asin(std::clamp(static_cast<double>(core::at(own_sun.toward, 1)), -1.0, 1.0)) / kDegreesToRadians;
    constants.to_light = {core::at(to_light, 0), core::at(to_light, 1), core::at(to_light, 2),
                          rt::direct_share_now(day, own_sun.found, own_elevation)};
    // (round S - one sun and one moon: the cone is the light's own disc - rt_shadow_softness retired; rt_shadow_rays
    // only says how finely it is sampled, one ray its centre)
    const bool soft = own.settings.rays > 1;
    // (round RR4 - the shader's sun_seen) who averages the disc's samples: Ray Reconstruction where it denoises the view -
    // one sample a pixel, new every frame, once it has frames since the last cut to average (rt_sun_samples); else a
    // temporal upscaler (the view it takes: ViewDrawn::scaled) - the setting's samples, new every frame; else nobody
    // (no upscaler, a split view, a picture) - the setting's samples, the same every frame
    const bool integrated = soft && view.scaled;
    const uint64_t cuts = frame_blend::cuts();
    if (!own.cut_known || cuts != own.cuts_seen) {
        own.cut_known = true;
        own.cuts_seen = cuts;
        own.cut_serial = state.frames.serial();
    }
    const uint32_t samples =
        rt_sun_samples(own.settings.rays, ray_reconstruction_active(), state.frames.serial() - own.cut_serial);
    const uint32_t pattern = integrated ? 1U + static_cast<uint32_t>(state.frames.serial() % kSunPatternFrames) : 0U;
    const float softness = day.on ? day.light_radius : rt::kSunRadiusDegrees;
    constants.shape = {
        soft ? static_cast<float>(std::tan(static_cast<double>(softness) * kDegreesToRadians)) : 0.0F,
        static_cast<float>(samples),
        // (round RR4) the primary surfaces' device address, its two words' bits (0 in a view without them)
        std::bit_cast<float>(static_cast<uint32_t>(primary.address & 0xFFFFFFFFULL)),
        std::bit_cast<float>(static_cast<uint32_t>(primary.address >> 32U))};
    // (round PG) and what is drawn apart - the clutter, the particles, the billboards (kMaskDrawnApart)
    const uint32_t mask =
        kMaskWorld | (own.settings.objects ? kMaskObjects : 0U) | (alpha ? kMaskAlphaTested : 0U) | kMaskDrawnApart |
        (pattern << 8U);
    constants.camera = {core::at(view.camera.position, 0), core::at(view.camera.position, 1),
                        core::at(view.camera.position, 2),
                        std::bit_cast<float>(mask)};

    VkCommandBuffer commands = outside_pass(state);
    // the scene's build (recorded earlier on this queue) before the rays read it
    // (and, for the alpha-tested casters, the geometry table's write before the shader reads it)
    const VkMemoryBarrier built{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                .pNext = nullptr,
                                .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_HOST_WRITE_BIT,
                                .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &built, 0, nullptr, 0, nullptr);
    if (clouds) { // (the freeze audit) the clouds' map, written by the sky pass's compute shader, before it is read
        const VkMemoryBarrier map_written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                          .pNext = nullptr,
                                          .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                          .dstAccessMask = VK_ACCESS_SHADER_READ_BIT};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1,
                             &map_written, 0, nullptr, 0, nullptr);
    }
    Memory::transition(commands, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    Memory::transition(commands, colour, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true);
    VkRenderingAttachmentInfo colour_info{};
    colour_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour_info.imageView = colour->attachment_view;
    colour_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_info.resolveMode = VK_RESOLVE_MODE_NONE;
    colour_info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    colour_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkRect2D area{.offset = {.x = static_cast<int32_t>(left), .y = static_cast<int32_t>(top)},
                        .extent = {.width = width, .height = height}};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = area;
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &colour_info;
    vkCmdBeginRendering(commands, &info);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkViewport viewport{.x = static_cast<float>(left),
                              .y = static_cast<float>(top),
                              .width = static_cast<float>(width),
                              .height = static_cast<float>(height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &area);
    const VkWriteDescriptorSetAccelerationStructureKHR scene{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &own.scene};
    const VkDescriptorImageInfo depth_image{.sampler = own.sampler,
                                            .imageView = depth->view,
                                            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo geometry{
        .buffer = frame_scene.geometry, .offset = 0, .range = alpha ? frame_scene.geometry_bytes : VK_WHOLE_SIZE};
    // (the freeze audit) the clouds' block: the map's place and light, from the ring
    struct CloudsBlock {
        std::array<float, 4> place{};
        std::array<float, 4> light{};
    } clouds_block{.place = cloud.place, .light = cloud.light};
    std::optional<RingSpan> clouds_span;
    if (clouds) {
        const void* const block_bytes = &clouds_block;
        clouds_span = state.ring.copy(std::span(static_cast<const uint8_t*>(block_bytes), sizeof(clouds_block)),
                                      state.uniform_alignment);
    }
    const VkDescriptorBufferInfo clouds_info{.buffer = clouds_span ? clouds_span->buffer : VK_NULL_HANDLE,
                                             .offset = clouds_span ? clouds_span->offset : 0,
                                             .range = sizeof(clouds_block)};
    std::array<VkWriteDescriptorSet, 5> writes{};
    for (VkWriteDescriptorSet& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.descriptorCount = 1;
    }
    VkWriteDescriptorSet& scene_write = writes.front();
    scene_write.pNext = &scene;
    scene_write.dstBinding = 0;
    scene_write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    VkWriteDescriptorSet& depth_write = writes.at(1);
    depth_write.dstBinding = 1;
    depth_write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    depth_write.pImageInfo = &depth_image;
    VkWriteDescriptorSet& geometry_write = writes.at(2);
    geometry_write.dstBinding = kBindingGeometry;
    geometry_write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    geometry_write.pBufferInfo = &geometry;
    // the writes pushed: 0-1, the geometry table's (alpha), the clouds' two (clouds) - in a row
    uint32_t pushed = 2;
    if (alpha) {
        ++pushed;
    }
    if (clouds) {
        VkWriteDescriptorSet& block_write = writes.at(pushed++);
        block_write.dstBinding = kBindingClouds;
        block_write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block_write.pBufferInfo = &clouds_info;
        VkWriteDescriptorSet& map_write = writes.at(pushed++);
        map_write.dstBinding = kBindingCloudMap;
        map_write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        map_write.pImageInfo = &cloud.image;
    }
    const VkPipelineLayout layout = alpha ? own.alpha_layout : own.layout;
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, pushed, writes.data());
    if (alpha) {
        const VkDescriptorSet material_set = state.materials.descriptor_set();
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, kMaterialSet, 1, &material_set, 0,
                                nullptr);
    }
    vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PassConstants), &constants);
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRendering(commands);
    // the targets back where the Gpu's passes expect them; its bound state forgotten (pipeline, descriptors, dynamics)
    for (Image* image : {colour, depth}) {
        if (image->layout != image->resting) {
            Memory::transition(commands, image, image->resting);
        }
    }
    state.bound = BoundState{};
    const uint64_t serial = state.frames.serial();
    colour->used = serial;
    depth->used = serial;
    ++own.passes;
    if (first_report(state, kReportFirstPass)) {
        const char* traced = "1 sample";
        if (colour->samples != VK_SAMPLE_COUNT_1_BIT) {
            traced = state.context.enabled_features().sampleRateShading == VK_TRUE ? "per sample" : "per pixel";
        }
        get_log("vulkan: rt_shadows: the first shadow pass (%ux%u, %s, the light's disc %.3f deg x %u samples%s%s%s)",
                width, height, traced, static_cast<double>(softness), samples,
                pattern != 0U ? " new every frame" : "", own.settings.objects ? ", objects cast" : "",
                alpha ? ", alpha-tested casters by their alpha" : "");
    }
    return true;
}
} // namespace

uint64_t rt_shadow_passes() { return shadows().passes; }

uint32_t rt_sun_samples(uint32_t setting, bool denoised, uint64_t frames_since_cut)
{
    if (setting <= 1) {
        return 1; // the disc's centre alone
    }
    return denoised && frames_since_cut >= kSunSettleFrames ? kSunSamplesDenoised : setting;
}

bool rt_shadows_take_cloud_shadows(Backend& state)
{
    const ShadowState& own = shadows();
    std::array<float, 3> toward{};
    return own.settings.on && !own.failed && ray_tracing_running(state) && own.scene != VK_NULL_HANDLE &&
           !cel_owns_shadows(state) && sun_direction(&toward) == Sun::kFound;
}

void release_rt_shadows(Backend& state)
{
    ShadowState& own = shadows();
    const VkDevice device = state.context.device();
    rt::set_object_shadows_replaced(false);
    if (device != nullptr) {
        for (const PassPipeline& made : own.pipelines) {
            vkDestroyPipeline(device, made.pipeline, nullptr);
        }
        if (own.vertex != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device, own.vertex, nullptr);
        }
        if (own.layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, own.layout, nullptr);
        }
        if (own.alpha_layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, own.alpha_layout, nullptr);
        }
        if (own.alpha_set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.alpha_set_layout, nullptr);
        }
        if (own.set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.set_layout, nullptr);
        }
        if (own.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, own.sampler, nullptr);
        }
    }
    own.pipelines.clear();
    own.vertex = VK_NULL_HANDLE;
    own.layout = VK_NULL_HANDLE;
    own.set_layout = VK_NULL_HANDLE;
    own.alpha_layout = VK_NULL_HANDLE;
    own.alpha_set_layout = VK_NULL_HANDLE;
    own.material_layout = VK_NULL_HANDLE;
    own.sampler = VK_NULL_HANDLE;
    own.scene = VK_NULL_HANDLE;
    own.failed = false;
}

} // namespace render::vulkan
